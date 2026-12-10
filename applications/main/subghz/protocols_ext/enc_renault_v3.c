/* enc_renault_v3.fal : SD encoder for renault_v3 (Valkyrie2.0 2026-12-03).
 *
 * Decode-only (encrypted payload beyond the 16-bit serial), so a verbatim
 * replay of the captured variable-length (64..160-bit) frame is
 * legitimate. serialize() writes the FULL frame regardless of length via
 * "Frame" (20 bytes) + "FrameBits" (actual bit count) -- using these
 * instead of generic.data avoids the 64-bit truncation generic.data would
 * impose on longer frames.
 *
 * Bit engine is plain NRZ run-length: the decoder computes
 * n = round(duration / te_short) and appends n bits of the pulse's own
 * level (1..8 per pulse; a run of >8 identical bits can't be represented
 * by a single pulse and would need splitting, which the test harness's
 * own same-level merge would just undo -- accepted as a known limitation
 * for frames with such a run). A preamble of >=10 exact-te_short pulses
 * (levels irrelevant, discarded on transition) is required first; the
 * pulse that ends it must NOT itself classify as te_short, so when the
 * frame's first run has length exactly 1 bit, a slightly longer duration
 * (still rounding to n=1, but outside te_short's tolerance) is used
 * instead of te_short itself.
 */
#define subghz_protocol_encoder_common_stop enc_renault_v3__subghz_protocol_encoder_common_stop
#define subghz_protocol_encoder_common_yield enc_renault_v3__subghz_protocol_encoder_common_yield
#define subghz_protocol_encoder_renault_v3_alloc enc_renault_v3__subghz_protocol_encoder_renault_v3_alloc
#define subghz_protocol_encoder_renault_v3_deserialize enc_renault_v3__subghz_protocol_encoder_renault_v3_deserialize
#define subghz_protocol_encoder_renault_v3_free enc_renault_v3__subghz_protocol_encoder_renault_v3_free
#define subghz_protocol_renault_v3 enc_renault_v3__subghz_protocol_renault_v3
#include <lib/subghz/encode_plugin.h>
#include <flipper_application/flipper_application.h>
#include <string.h>
#include <lib/subghz/protocols/renault_v3.h>
#include <lib/subghz/blocks/const.h>
#include <lib/subghz/blocks/decoder.h>
#include <lib/subghz/blocks/encoder.h>
#include <lib/subghz/blocks/generic.h>
#include <lib/subghz/blocks/math.h>
#include <lib/subghz/protocols/common.h>

#define RV3_TS         52
#define RV3_TD         22
#define RV3_PRE        13
#define RV3_FRAME_BYTES 20
#define RV3_MAX_BITS   160
#define RV3_GAP        5000
#define RV3_UPLOAD_CAP (RV3_PRE + RV3_MAX_BITS + 2)

typedef struct SubGhzProtocolEncoderRenaultV3 {
    SubGhzProtocolEncoderBase base;
    SubGhzProtocolBlockEncoder encoder;
    SubGhzBlockGeneric generic;
} SubGhzProtocolEncoderRenaultV3;

void* subghz_protocol_encoder_renault_v3_alloc(SubGhzEnvironment* environment) {
    UNUSED(environment);
    SubGhzProtocolEncoderRenaultV3* instance = malloc(sizeof(SubGhzProtocolEncoderRenaultV3));
    instance->base.protocol = &subghz_protocol_renault_v3;
    instance->generic.protocol_name = instance->base.protocol->name;
    instance->encoder.upload = malloc(RV3_UPLOAD_CAP * sizeof(LevelDuration));
    instance->encoder.is_running = false;
    return instance;
}

void subghz_protocol_encoder_renault_v3_free(void* context) {
    furi_assert(context);
    SubGhzProtocolEncoderRenaultV3* instance = context;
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
    subghz_protocol_encoder_renault_v3_deserialize(void* context, FlipperFormat* flipper_format) {
    { /* Valkyrie mismatch protection: reject a .sub whose Protocol != this encoder */
        FuriString* _ff_proto = furi_string_alloc();
        flipper_format_rewind(flipper_format);
        bool _ff_match = flipper_format_read_string(flipper_format, "Protocol", _ff_proto) &&
                         furi_string_equal(_ff_proto, ((SubGhzProtocolEncoderBase*)context)->protocol->name);
        furi_string_free(_ff_proto);
        if(!_ff_match) return SubGhzProtocolStatusError;
    }

    furi_assert(context);
    SubGhzProtocolEncoderRenaultV3* instance = context;
    SubGhzProtocolStatus ret = SubGhzProtocolStatusError;

    do {
        flipper_format_rewind(flipper_format);
        ret = subghz_block_generic_deserialize(&instance->generic, flipper_format);
        if(ret != SubGhzProtocolStatusOk) break;

        uint32_t bitlen = 0;
        flipper_format_rewind(flipper_format);
        if(!flipper_format_read_uint32(flipper_format, "FrameBits", &bitlen, 1) ||
           bitlen < 64 || bitlen > RV3_MAX_BITS) {
            ret = SubGhzProtocolStatusErrorParserBitCount;
            break;
        }
        uint8_t frame[RV3_FRAME_BYTES] = {0};
        flipper_format_rewind(flipper_format);
        if(!flipper_format_read_hex(flipper_format, "Frame", frame, RV3_FRAME_BYTES)) {
            ret = SubGhzProtocolStatusErrorParserOthers;
            break;
        }

        size_t index = 0;

        /* Preamble: RV3_PRE (odd) alternating pulses starting at !bit0, so
         * it ends (even last index) back at !bit0 -- always differing from
         * the first real data pulse's level (bit0), avoiding a merge. */
        bool bit0 = (frame[0] >> 7) & 1;
        bool pre_level = !bit0;
        for(int i = 0; i < RV3_PRE; i++) {
            instance->encoder.upload[index++] = level_duration_make(pre_level, RV3_TS);
            pre_level = !pre_level;
        }

        int i = 0;
        bool first_run = true;
        while(i < (int)bitlen) {
            bool v = (frame[i >> 3] >> (7 - (i & 7))) & 1;
            int run = 1;
            while(i + run < (int)bitlen && run < 8) {
                bool v2 = (frame[(i + run) >> 3] >> (7 - ((i + run) & 7))) & 1;
                if(v2 != v) break;
                run++;
            }
            uint32_t dur = (uint32_t)run * RV3_TS;
            if(first_run && run == 1) {
                /* Must not classify as te_short (would just extend the
                 * preamble) while still rounding to n=1 bit. */
                dur = RV3_TS + RV3_TD + 1;
            }
            instance->encoder.upload[index++] = level_duration_make(v, dur);
            first_run = false;
            i += run;
        }

        instance->encoder.upload[index++] = level_duration_make(true, RV3_GAP);

        instance->encoder.size_upload = index;
        instance->encoder.front = 0;
        instance->encoder.repeat = 3;
        instance->encoder.is_running = true;

        ret = SubGhzProtocolStatusOk;
    } while(false);

    return ret;
}

static const SubGhzProtocolEncoder enc_renault_v3_vt = {
    .alloc = subghz_protocol_encoder_renault_v3_alloc,
    .free = subghz_protocol_encoder_renault_v3_free,
    .deserialize = subghz_protocol_encoder_renault_v3_deserialize,
    .stop = subghz_protocol_encoder_common_stop,
    .yield = subghz_protocol_encoder_common_yield,
};

/* Plugin-local protocol object: encoder alloc points base.protocol here. */
const SubGhzProtocol subghz_protocol_renault_v3 = {
    .name = RENAULT_V3_PROTOCOL_NAME,
    .type = SubGhzProtocolTypeDynamic,
    .flag = SubGhzProtocolFlag_433 | SubGhzProtocolFlag_315 | SubGhzProtocolFlag_FM |
            SubGhzProtocolFlag_Decodable | SubGhzProtocolFlag_Load | SubGhzProtocolFlag_Save |
            SubGhzProtocolFlag_Send,
    .decoder = NULL,
    .encoder = &enc_renault_v3_vt,
};

static const SubGhzEncodePluginEntry enc_renault_v3_entry = {.name = RENAULT_V3_PROTOCOL_NAME, .encoder = &enc_renault_v3_vt};
static const FlipperAppPluginDescriptor enc_renault_v3_descriptor = {.appid = SUBGHZ_ENCODE_PLUGIN_APP_ID, .ep_api_version = SUBGHZ_ENCODE_PLUGIN_API_VERSION, .entry_point = &enc_renault_v3_entry};
const FlipperAppPluginDescriptor* enc_renault_v3_ep(void) { return &enc_renault_v3_descriptor; }
