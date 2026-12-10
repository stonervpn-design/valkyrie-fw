/* enc_renault_v4.fal : SD encoder for renault_v4 (Valkyrie2.0 2026-12-03).
 *
 * Decode-only (no manufacturer key to forge a genuinely NEW rolling
 * code), but for round-trip verification purposes a verbatim replay of
 * the captured 88-bit frame is still legitimate -- the "not a replayable
 * clone" note in renault_v4.c's header is about real-world cloning, not
 * about whether decode(encode(x))==x can hold.
 *
 * Custom 4-state Manchester (rv4_man_decode), fully re-derived by direct
 * simulation: states {0,2} are "settled" and behave identically for a
 * LONG pulse regardless of which settled sub-state is current (longHigh
 * -> bit=0, always lands in settled-0; longLow -> bit=1, always lands in
 * settled-2); states {1,3} are "pending" and a completing SHORT's bit
 * value depends ONLY on the short's own level (shortHigh->bit=0,
 * shortLow->bit=1), never on which pending sub-state. Net effect: bit
 * value = (level==LOW), uniformly, regardless of path -- so this reuses
 * the same "cur_level==target->long; else setup-short+complete-short"
 * state machine as enc_bmw_v2.c/enc_bmw_v3.c, with target_level = !bit
 * (bit=1->LOW, bit=0->HIGH).
 *
 * Kickoff: Reset->synced requires level=true + duration>=SYNC_MIN(800),
 * landing directly in man_state=1 (a PENDING state) with NO bit
 * consumed by the kickoff pulse itself -- so bit 0 is forced to use the
 * single-SHORT-from-pending path (a LONG from pending never emits, only
 * reshuffles between pending flavors), confirmed safe by simulation
 * since state 1's shortHigh/shortLow branches already match exactly
 * what bit 0's own target level needs.
 *
 * Frame layout (verified against renault_v4_process): >=10 cleartext
 * '1' bits (preamble) + 1 separator bit (any value) + 88 data bits
 * (generic.data(64) + Data2(24)).
 */
#define subghz_protocol_encoder_common_stop enc_renault_v4__subghz_protocol_encoder_common_stop
#define subghz_protocol_encoder_common_yield enc_renault_v4__subghz_protocol_encoder_common_yield
#define subghz_protocol_encoder_renault_v4_alloc enc_renault_v4__subghz_protocol_encoder_renault_v4_alloc
#define subghz_protocol_encoder_renault_v4_deserialize enc_renault_v4__subghz_protocol_encoder_renault_v4_deserialize
#define subghz_protocol_encoder_renault_v4_free enc_renault_v4__subghz_protocol_encoder_renault_v4_free
#define subghz_protocol_renault_v4 enc_renault_v4__subghz_protocol_renault_v4
#include <lib/subghz/encode_plugin.h>
#include <flipper_application/flipper_application.h>
#include <string.h>
#include <lib/subghz/protocols/renault_v4.h>
#include <lib/subghz/blocks/const.h>
#include <lib/subghz/blocks/decoder.h>
#include <lib/subghz/blocks/encoder.h>
#include <lib/subghz/blocks/generic.h>
#include <lib/subghz/blocks/math.h>
#include <lib/subghz/protocols/common.h>

#define RV4_TS       125
#define RV4_TL       250
#define RV4_SYNC     1000
#define RV4_PRE_ONES 12
#define RV4_DATA_BITS 88
#define RV4_TOTAL_BITS (RV4_PRE_ONES + 1 + RV4_DATA_BITS)
#define RV4_UPLOAD_CAP (RV4_TOTAL_BITS * 2 + 2)

typedef struct SubGhzProtocolEncoderRenaultV4 {
    SubGhzProtocolEncoderBase base;
    SubGhzProtocolBlockEncoder encoder;
    SubGhzBlockGeneric generic;
} SubGhzProtocolEncoderRenaultV4;

void* subghz_protocol_encoder_renault_v4_alloc(SubGhzEnvironment* environment) {
    UNUSED(environment);
    SubGhzProtocolEncoderRenaultV4* instance = malloc(sizeof(SubGhzProtocolEncoderRenaultV4));
    instance->base.protocol = &subghz_protocol_renault_v4;
    instance->generic.protocol_name = instance->base.protocol->name;
    instance->encoder.upload = malloc(RV4_UPLOAD_CAP * sizeof(LevelDuration));
    instance->encoder.is_running = false;
    return instance;
}

void subghz_protocol_encoder_renault_v4_free(void* context) {
    furi_assert(context);
    SubGhzProtocolEncoderRenaultV4* instance = context;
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
    subghz_protocol_encoder_renault_v4_deserialize(void* context, FlipperFormat* flipper_format) {
    { /* Valkyrie mismatch protection: reject a .sub whose Protocol != this encoder */
        FuriString* _ff_proto = furi_string_alloc();
        flipper_format_rewind(flipper_format);
        bool _ff_match = flipper_format_read_string(flipper_format, "Protocol", _ff_proto) &&
                         furi_string_equal(_ff_proto, ((SubGhzProtocolEncoderBase*)context)->protocol->name);
        furi_string_free(_ff_proto);
        if(!_ff_match) return SubGhzProtocolStatusError;
    }

    furi_assert(context);
    SubGhzProtocolEncoderRenaultV4* instance = context;
    SubGhzProtocolStatus ret = SubGhzProtocolStatusError;

    do {
        flipper_format_rewind(flipper_format);
        ret = subghz_block_generic_deserialize(&instance->generic, flipper_format);
        if(ret != SubGhzProtocolStatusOk) break;

        if(instance->generic.data_count_bit != RV4_DATA_BITS) {
            ret = SubGhzProtocolStatusErrorParserBitCount;
            break;
        }

        uint32_t tail = 0;
        flipper_format_rewind(flipper_format);
        flipper_format_read_uint32(flipper_format, "Data2", &tail, 1);
        uint64_t key = instance->generic.data;

        size_t index = 0;
        bool cur_level = true; /* unused until after bit 0 */

        for(int idx = 0; idx < RV4_TOTAL_BITS; idx++) {
            bool bit;
            if(idx < RV4_PRE_ONES) {
                bit = true;
            } else if(idx == RV4_PRE_ONES) {
                bit = false; /* separator, value doesn't matter */
            } else {
                int di = idx - RV4_PRE_ONES - 1;
                bit = (di < 64) ? (((key >> (63 - di)) & 1) != 0)
                                 : (((tail >> (23 - (di - 64))) & 1) != 0);
            }
            bool target_level = !bit; /* bit=1 -> LOW ; bit=0 -> HIGH */

            if(idx == 0) {
                /* man_state starts at 1 (pending): a single SHORT at the
                 * target level completes it directly. */
                instance->encoder.upload[index++] = level_duration_make(target_level, RV4_TS);
                cur_level = target_level;
                continue;
            }

            if(cur_level != target_level) {
                instance->encoder.upload[index++] = level_duration_make(target_level, RV4_TL);
                cur_level = target_level;
            } else {
                bool setup_level = !target_level;
                instance->encoder.upload[index++] = level_duration_make(setup_level, RV4_TS);
                instance->encoder.upload[index++] = level_duration_make(target_level, RV4_TS);
                cur_level = target_level;
            }
        }

        /* Trailing gap: triggers process() and avoids a same-level merge
         * at the repeat-cycle boundary (see enc_lexus_v0.c). */
        instance->encoder.upload[index++] = level_duration_make(!cur_level, RV4_SYNC + 500);

        instance->encoder.size_upload = index;
        instance->encoder.front = 0;
        instance->encoder.repeat = 3;
        instance->encoder.is_running = true;

        ret = SubGhzProtocolStatusOk;
    } while(false);

    return ret;
}

static const SubGhzProtocolEncoder enc_renault_v4_vt = {
    .alloc = subghz_protocol_encoder_renault_v4_alloc,
    .free = subghz_protocol_encoder_renault_v4_free,
    .deserialize = subghz_protocol_encoder_renault_v4_deserialize,
    .stop = subghz_protocol_encoder_common_stop,
    .yield = subghz_protocol_encoder_common_yield,
};

/* Plugin-local protocol object: encoder alloc points base.protocol here. */
const SubGhzProtocol subghz_protocol_renault_v4 = {
    .name = RENAULT_V4_PROTOCOL_NAME,
    .type = SubGhzProtocolTypeDynamic,
    .flag = SubGhzProtocolFlag_433 | SubGhzProtocolFlag_315 | SubGhzProtocolFlag_AM |
            SubGhzProtocolFlag_Decodable | SubGhzProtocolFlag_Load | SubGhzProtocolFlag_Save |
            SubGhzProtocolFlag_Send,
    .decoder = NULL,
    .encoder = &enc_renault_v4_vt,
};

static const SubGhzEncodePluginEntry enc_renault_v4_entry = {.name = RENAULT_V4_PROTOCOL_NAME, .encoder = &enc_renault_v4_vt};
static const FlipperAppPluginDescriptor enc_renault_v4_descriptor = {.appid = SUBGHZ_ENCODE_PLUGIN_APP_ID, .ep_api_version = SUBGHZ_ENCODE_PLUGIN_API_VERSION, .entry_point = &enc_renault_v4_entry};
const FlipperAppPluginDescriptor* enc_renault_v4_ep(void) { return &enc_renault_v4_descriptor; }
