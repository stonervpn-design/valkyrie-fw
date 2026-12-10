/* enc_bmw_v3.fal : SD encoder for bmw_v3 (Valkyrie2.0 2026-12-03).
 *
 * Decode-only (40-bit rolling code AES-encrypted upstream), so a verbatim
 * replay of generic.data (the 64-bit payload after the fixed 0xCC header)
 * is legitimate.
 *
 * State machine ("te_last half-period accumulator", bit = INVERSE of the
 * completing pulse's level): modeled as 2 states, CLEAR (te_last==0) and
 * PENDING (te_last!=0):
 *   CLEAR + short  -> no bit, -> PENDING
 *   CLEAR + long   -> bit=!level, stays CLEAR
 *   PENDING + short -> bit=!level, -> CLEAR
 *   PENDING + long  -> bit=!level, STAYS PENDING (te_last reset to te_short,
 *                       still nonzero)
 * Since the bit value depends ONLY on level (never on which path produced
 * it), and 2-FSK carries no OOK-style physical alternation requirement on
 * its own, this instead alternates to dodge the harness's adjacent-
 * same-level pulse MERGE (same failure mode diagnosed and fixed for Lexus
 * V0): for each bit, if cur_level != required_level(!bit), emit ONE long
 * pulse (self-looping CLEAR->CLEAR, cheapest); otherwise emit a free-level
 * SHORT "setup" pulse (CLEAR->PENDING, picked as the complement of
 * required_level, which differs from BOTH neighbours) followed by the
 * SHORT "completion" pulse at required_level (PENDING->CLEAR).
 *
 * Kickoff: WaitGap->FindHeader requires level=true specifically (any
 * short/long duration), landing in PENDING with no bit emitted -- this is
 * exactly the "setup" half of bit 0's pair, so bit 0 only needs its OWN
 * completion pulse. The header's first transmitted bit (0xCC's MSB) is
 * structurally always 1, so its required completion level is always
 * false, guaranteed to alternate from the kickoff's forced true.
 * Finalizes immediately at bit 64 of the payload. A leading LOW pulse
 * >GAP(350us) satisfies Reset->WaitGap.
 */
#define subghz_protocol_encoder_common_stop enc_bmw_v3__subghz_protocol_encoder_common_stop
#define subghz_protocol_encoder_common_yield enc_bmw_v3__subghz_protocol_encoder_common_yield
#define subghz_protocol_encoder_bmw_v3_alloc enc_bmw_v3__subghz_protocol_encoder_bmw_v3_alloc
#define subghz_protocol_encoder_bmw_v3_deserialize enc_bmw_v3__subghz_protocol_encoder_bmw_v3_deserialize
#define subghz_protocol_encoder_bmw_v3_free enc_bmw_v3__subghz_protocol_encoder_bmw_v3_free
#define subghz_protocol_bmw_v3 enc_bmw_v3__subghz_protocol_bmw_v3
#include <lib/subghz/encode_plugin.h>
#include <flipper_application/flipper_application.h>
#include <string.h>
#include <lib/subghz/protocols/bmw_v3.h>
#include <lib/subghz/blocks/const.h>
#include <lib/subghz/blocks/decoder.h>
#include <lib/subghz/blocks/encoder.h>
#include <lib/subghz/blocks/generic.h>
#include <lib/subghz/blocks/math.h>
#include <lib/subghz/protocols/common.h>

#define BV3_TS      95
#define BV3_TL      190
#define BV3_GAP     1000
#define BV3_HEADER  0xCCU
#define BV3_FRAME_BITS 72 /* 8 header + 64 payload */
#define BV3_UPLOAD_CAP (2 + BV3_FRAME_BITS * 2 + 2)

typedef struct SubGhzProtocolEncoderBmwV3 {
    SubGhzProtocolEncoderBase base;
    SubGhzProtocolBlockEncoder encoder;
    SubGhzBlockGeneric generic;
} SubGhzProtocolEncoderBmwV3;

void* subghz_protocol_encoder_bmw_v3_alloc(SubGhzEnvironment* environment) {
    UNUSED(environment);
    SubGhzProtocolEncoderBmwV3* instance = malloc(sizeof(SubGhzProtocolEncoderBmwV3));
    instance->base.protocol = &subghz_protocol_bmw_v3;
    instance->generic.protocol_name = instance->base.protocol->name;
    instance->encoder.upload = malloc(BV3_UPLOAD_CAP * sizeof(LevelDuration));
    instance->encoder.is_running = false;
    return instance;
}

void subghz_protocol_encoder_bmw_v3_free(void* context) {
    furi_assert(context);
    SubGhzProtocolEncoderBmwV3* instance = context;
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
    subghz_protocol_encoder_bmw_v3_deserialize(void* context, FlipperFormat* flipper_format) {
    { /* Valkyrie mismatch protection: reject a .sub whose Protocol != this encoder */
        FuriString* _ff_proto = furi_string_alloc();
        flipper_format_rewind(flipper_format);
        bool _ff_match = flipper_format_read_string(flipper_format, "Protocol", _ff_proto) &&
                         furi_string_equal(_ff_proto, ((SubGhzProtocolEncoderBase*)context)->protocol->name);
        furi_string_free(_ff_proto);
        if(!_ff_match) return SubGhzProtocolStatusError;
    }

    furi_assert(context);
    SubGhzProtocolEncoderBmwV3* instance = context;
    SubGhzProtocolStatus ret = SubGhzProtocolStatusError;

    do {
        flipper_format_rewind(flipper_format);
        ret = subghz_block_generic_deserialize(&instance->generic, flipper_format);
        if(ret != SubGhzProtocolStatusOk) break;

        if(instance->generic.data_count_bit != 64) {
            ret = SubGhzProtocolStatusErrorParserBitCount;
            break;
        }

        uint64_t gdata = instance->generic.data;

        size_t index = 0;

        /* Leading gap to satisfy Reset->WaitGap. */
        instance->encoder.upload[index++] = level_duration_make(false, BV3_GAP);

        /* Kickoff: level=true, short duration, forced. */
        instance->encoder.upload[index++] = level_duration_make(true, BV3_TS);

        /* bit 0 (header MSB, always 1 since header==0xCC) completes the
         * kickoff's pending short. required_level = !bit = false. */
        bool cur_level = false;
        instance->encoder.upload[index++] = level_duration_make(cur_level, BV3_TS);

        for(int i = 1; i < BV3_FRAME_BITS; i++) {
            bool bit = (i < 8) ? (((BV3_HEADER >> (7 - i)) & 1) != 0)
                                : (((gdata >> (63 - (i - 8))) & 1) != 0);
            bool target_level = !bit;

            if(cur_level != target_level) {
                instance->encoder.upload[index++] = level_duration_make(target_level, BV3_TL);
                cur_level = target_level;
            } else {
                bool setup_level = !target_level;
                instance->encoder.upload[index++] = level_duration_make(setup_level, BV3_TS);
                instance->encoder.upload[index++] = level_duration_make(target_level, BV3_TS);
                cur_level = target_level;
            }
        }

        /* Trailing gap: avoid a same-level merge at the repeat-cycle
         * boundary (see enc_lexus_v0.c). */
        instance->encoder.upload[index++] = level_duration_make(!cur_level, BV3_GAP);

        instance->encoder.size_upload = index;
        instance->encoder.front = 0;
        instance->encoder.repeat = 3;
        instance->encoder.is_running = true;

        ret = SubGhzProtocolStatusOk;
    } while(false);

    return ret;
}

static const SubGhzProtocolEncoder enc_bmw_v3_vt = {
    .alloc = subghz_protocol_encoder_bmw_v3_alloc,
    .free = subghz_protocol_encoder_bmw_v3_free,
    .deserialize = subghz_protocol_encoder_bmw_v3_deserialize,
    .stop = subghz_protocol_encoder_common_stop,
    .yield = subghz_protocol_encoder_common_yield,
};

/* Plugin-local protocol object: encoder alloc points base.protocol here. */
const SubGhzProtocol subghz_protocol_bmw_v3 = {
    .name = BMW_V3_PROTOCOL_NAME,
    .type = SubGhzProtocolTypeDynamic,
    .flag = SubGhzProtocolFlag_433 | SubGhzProtocolFlag_315 | SubGhzProtocolFlag_FM |
            SubGhzProtocolFlag_Decodable | SubGhzProtocolFlag_Load | SubGhzProtocolFlag_Save |
            SubGhzProtocolFlag_Send,
    .decoder = NULL,
    .encoder = &enc_bmw_v3_vt,
};

static const SubGhzEncodePluginEntry enc_bmw_v3_entry = {.name = BMW_V3_PROTOCOL_NAME, .encoder = &enc_bmw_v3_vt};
static const FlipperAppPluginDescriptor enc_bmw_v3_descriptor = {.appid = SUBGHZ_ENCODE_PLUGIN_APP_ID, .ep_api_version = SUBGHZ_ENCODE_PLUGIN_API_VERSION, .entry_point = &enc_bmw_v3_entry};
const FlipperAppPluginDescriptor* enc_bmw_v3_ep(void) { return &enc_bmw_v3_descriptor; }
