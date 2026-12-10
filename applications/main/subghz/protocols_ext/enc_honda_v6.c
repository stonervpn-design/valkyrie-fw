/* enc_honda_v6.fal : SD encoder for honda_v6 (Valkyrie2.0 2026-12-03).
 *
 * honda_v6.c's decoder is multi-modal (stock45 / pandora / 313-trit), all
 * decode-only with no cipher: generic.data already holds the full raw
 * frame bits, so there is nothing to crack -- a verbatim replay is
 * legitimate. This encoder covers the "stock45" mode only (the simplest
 * of the three): a 45-bit Manchester frame (te 100/200us), preamble of
 * >=20 short pulses then a long pulse, no CRC. Pandora and 313-trit
 * frames are rejected in deserialize rather than silently mis-encoded.
 *
 * Manchester scheme matches lib/toolbox/manchester_decoder.c exactly (same
 * table as KIA/HYU V5's inlined copy, already verified empirically): from
 * the Mid1 reset state, a lone LongHigh pulse yields bit=0 and nothing
 * else yields a bit from a single pulse. So each bit is encoded as either
 * one long pulse (when it naturally continues the alternating level) or a
 * short+short pair (when a free extra half-step is needed first) -- this
 * keeps every physical pulse correctly alternating in level throughout.
 * The preamble's ending long pulse is deliberately sent LOW (LongLow),
 * which the decoder's Manchester table does not resolve into a bit from
 * Mid1, so bit 0 of the 45-bit frame is produced cleanly by the first
 * Collect-state pulse using the same algorithm as every other bit.
 */
#define subghz_protocol_encoder_common_stop enc_honda_v6__subghz_protocol_encoder_common_stop
#define subghz_protocol_encoder_common_yield enc_honda_v6__subghz_protocol_encoder_common_yield
#define subghz_protocol_encoder_honda_v6_alloc enc_honda_v6__subghz_protocol_encoder_honda_v6_alloc
#define subghz_protocol_encoder_honda_v6_deserialize enc_honda_v6__subghz_protocol_encoder_honda_v6_deserialize
#define subghz_protocol_encoder_honda_v6_free enc_honda_v6__subghz_protocol_encoder_honda_v6_free
#define subghz_protocol_honda_v6 enc_honda_v6__subghz_protocol_honda_v6
#include <lib/subghz/encode_plugin.h>
#include <flipper_application/flipper_application.h>
#include <string.h>
#include <lib/subghz/protocols/honda_v6.h>
#include <lib/subghz/blocks/const.h>
#include <lib/subghz/blocks/decoder.h>
#include <lib/subghz/blocks/encoder.h>
#include <lib/subghz/blocks/generic.h>
#include <lib/subghz/blocks/math.h>
#include <lib/subghz/protocols/common.h>

#define HV6_TS          100
#define HV6_TL          200
#define HV6_STOCK_BITS  45
#define HV6_PRE_SHORT   24
#define HV6_GAP         5000
#define HV6_UPLOAD_CAP  (1 + HV6_PRE_SHORT + 1 + HV6_STOCK_BITS * 2 + 2)

typedef struct SubGhzProtocolEncoderHondaV6 {
    SubGhzProtocolEncoderBase base;
    SubGhzProtocolBlockEncoder encoder;
    SubGhzBlockGeneric generic;
} SubGhzProtocolEncoderHondaV6;

void* subghz_protocol_encoder_honda_v6_alloc(SubGhzEnvironment* environment) {
    UNUSED(environment);
    SubGhzProtocolEncoderHondaV6* instance = malloc(sizeof(SubGhzProtocolEncoderHondaV6));
    instance->base.protocol = &subghz_protocol_honda_v6;
    instance->generic.protocol_name = instance->base.protocol->name;
    instance->encoder.upload = malloc(HV6_UPLOAD_CAP * sizeof(LevelDuration));
    instance->encoder.is_running = false;
    return instance;
}

void subghz_protocol_encoder_honda_v6_free(void* context) {
    furi_assert(context);
    SubGhzProtocolEncoderHondaV6* instance = context;
    if(instance->encoder.upload) free(instance->encoder.upload);
    free(instance);
}

/* vendored from lib/subghz/protocols/common.c (not exported) */
void subghz_protocol_encoder_common_stop(void* context) {
    SubGhzProtocolEncoderCommon* instance = context;
    instance->encoder.is_running = false;
}

/* vendored from lib/subghz/protocols/common.c (not exported) */
LevelDuration subghz_protocol_encoder_common_yield(void* context) {
    SubGhzProtocolEncoderCommon* instance = context;

    if(instance->encoder.repeat == 0 || !instance->encoder.is_running) {
        instance->encoder.is_running = false;
        return level_duration_reset();
    }

    LevelDuration ret = instance->encoder.upload[instance->encoder.front];

    if(++instance->encoder.front == instance->encoder.size_upload) {
        if(!subghz_block_generic_global.endless_tx) instance->encoder.repeat--;
        instance->encoder.front = 0;
    }

    return ret;
}

SubGhzProtocolStatus
    subghz_protocol_encoder_honda_v6_deserialize(void* context, FlipperFormat* flipper_format) {
    { /* Valkyrie mismatch protection: reject a .sub whose Protocol != this encoder */
        FuriString* _ff_proto = furi_string_alloc();
        flipper_format_rewind(flipper_format);
        bool _ff_match = flipper_format_read_string(flipper_format, "Protocol", _ff_proto) &&
                         furi_string_equal(_ff_proto, ((SubGhzProtocolEncoderBase*)context)->protocol->name);
        furi_string_free(_ff_proto);
        if(!_ff_match) return SubGhzProtocolStatusError;
    }

    furi_assert(context);
    SubGhzProtocolEncoderHondaV6* instance = context;
    SubGhzProtocolStatus ret = SubGhzProtocolStatusError;

    do {
        flipper_format_rewind(flipper_format);
        ret = subghz_block_generic_deserialize(&instance->generic, flipper_format);
        if(ret != SubGhzProtocolStatusOk) break;

        if(instance->generic.data_count_bit != HV6_STOCK_BITS) {
            /* Pandora (135-bit) and 313-trit (100-140-bit, 3-level) frames
             * need their own framing -- not implemented here. Fail clean
             * rather than emit something that looks plausible and isn't. */
            ret = SubGhzProtocolStatusErrorParserBitCount;
            break;
        }

        uint64_t norm = instance->generic.data & 0x1FFFFFFFFFFFULL; /* low 45 bits */

        size_t index = 0;

        /* Kickoff: short, HIGH (required by the decoder's Reset step). */
        instance->encoder.upload[index++] = level_duration_make(true, HV6_TS);

        /* Preamble: HV6_PRE_SHORT more short pulses (>=20 required), simply
         * alternating from the kickoff (starts LOW, HV6_PRE_SHORT is even
         * so it ends back on HIGH, matching the preamble-end pulse below). */
        bool cur_level = false;
        for(int i = 0; i < HV6_PRE_SHORT; i++) {
            instance->encoder.upload[index++] = level_duration_make(cur_level, HV6_TS);
            cur_level = !cur_level;
        }

        /* Preamble-ending long pulse, forced LOW: from the Manchester
         * decoder's Mid1 reset state, a lone LongLow resolves to NO bit
         * (verified against lib/toolbox/manchester_decoder.c's table), so
         * bit 0 of the real frame below starts cleanly from Mid1. */
        instance->encoder.upload[index++] = level_duration_make(false, HV6_TL);

        /* Each data bit is encoded from the Manchester decoder's CURRENT
         * state (Mid1 after bit value 1, Mid0 after bit value 0), verified
         * against the full transition table -- NOT from a simple "pulse
         * level equals bit value" shortcut, which does not hold for this
         * table:
         *   from Mid1: bit=0 -> one LongHigh pulse (state becomes Mid0)
         *              bit=1 -> ShortHigh,ShortLow pair (stays Mid1)
         *   from Mid0: bit=1 -> one LongLow pulse (state becomes Mid1)
         *              bit=0 -> ShortLow,ShortHigh pair (stays Mid0)
         * This keeps every pulse correctly alternating in level on its
         * own, with no separate "expected level" bookkeeping needed. */
        bool man_mid1 = true;
        bool last_level = false; /* set below before first use */
        for(int i = 0; i < HV6_STOCK_BITS; i++) {
            bool v = ((norm >> (HV6_STOCK_BITS - 1 - i)) & 1) != 0;
            if(man_mid1) {
                if(!v) {
                    instance->encoder.upload[index++] = level_duration_make(true, HV6_TL);
                    last_level = true;
                    man_mid1 = false;
                } else {
                    instance->encoder.upload[index++] = level_duration_make(true, HV6_TS);
                    instance->encoder.upload[index++] = level_duration_make(false, HV6_TS);
                    last_level = false;
                    man_mid1 = true;
                }
            } else {
                if(v) {
                    instance->encoder.upload[index++] = level_duration_make(false, HV6_TL);
                    last_level = false;
                    man_mid1 = true;
                } else {
                    instance->encoder.upload[index++] = level_duration_make(false, HV6_TS);
                    instance->encoder.upload[index++] = level_duration_make(true, HV6_TS);
                    last_level = true;
                    man_mid1 = false;
                }
            }
        }

        /* Filler + terminator: the filler (opposite of the last real pulse,
         * so it can never merge into it) is a verified no-op from either
         * Manchester state; the terminator (opposite of the filler) is the
         * unambiguous non-short/non-long gap this decoder's stock45 path
         * needs to finalize a frame. Both orderings of which one ends up
         * HIGH/LOW were checked against the full transition table -- the
         * decoder's one piece of extra handling for a LOW terminator never
         * produces a spurious 46th bit from either resulting state. */
        instance->encoder.upload[index++] = level_duration_make(!last_level, HV6_TS);
        instance->encoder.upload[index++] = level_duration_make(last_level, HV6_GAP);

        instance->encoder.size_upload = index;
        instance->encoder.front = 0;
        instance->encoder.repeat = 3;
        instance->encoder.is_running = true;

        ret = SubGhzProtocolStatusOk;
    } while(false);

    return ret;
}

static const SubGhzProtocolEncoder enc_honda_v6_vt = {
    .alloc = subghz_protocol_encoder_honda_v6_alloc,
    .free = subghz_protocol_encoder_honda_v6_free,
    .deserialize = subghz_protocol_encoder_honda_v6_deserialize,
    .stop = subghz_protocol_encoder_common_stop,
    .yield = subghz_protocol_encoder_common_yield,
};

/* Plugin-local protocol object: encoder alloc points base.protocol here. */
const SubGhzProtocol subghz_protocol_honda_v6 = {
    .name = HONDA_V6_PROTOCOL_NAME,
    .type = SubGhzProtocolTypeDynamic,
    .flag = SubGhzProtocolFlag_433 | SubGhzProtocolFlag_315 | SubGhzProtocolFlag_FM |
            SubGhzProtocolFlag_Decodable | SubGhzProtocolFlag_Load | SubGhzProtocolFlag_Save |
            SubGhzProtocolFlag_Send,
    .decoder = NULL,
    .encoder = &enc_honda_v6_vt,
};

static const SubGhzEncodePluginEntry enc_honda_v6_entry = {.name = HONDA_V6_PROTOCOL_NAME, .encoder = &enc_honda_v6_vt};
static const FlipperAppPluginDescriptor enc_honda_v6_descriptor = {.appid = SUBGHZ_ENCODE_PLUGIN_APP_ID, .ep_api_version = SUBGHZ_ENCODE_PLUGIN_API_VERSION, .entry_point = &enc_honda_v6_entry};
const FlipperAppPluginDescriptor* enc_honda_v6_ep(void) { return &enc_honda_v6_descriptor; }
