/* enc_audi_v2.fal : SD encoder for audi_v2 (Valkyrie2.0 2026-12-03).
 *
 * Decode-only (64-bit body encrypted upstream), so a verbatim replay of the
 * captured frame is legitimate. Uses the SAME standard manchester_decoder.c
 * table/convention as Honda V6 (confirmed from audi_v2_event()'s level
 * mapping, which is NOT inverted despite the file's own comment -- level=
 * true maps to ShortHigh/LongHigh exactly as the shared table expects), so
 * the same verified state-based encoding rule applies (see enc_honda_v6.c's
 * header comment for the derivation).
 *
 * Preamble: >=40 short pulses (level unconstrained by the decoder), then one
 * LONG pulse whose resulting Manchester bit is discarded by the decoder --
 * only its STATE TRANSITION matters. Using LongLow for this primer keeps
 * the state at Mid1 (a verified no-op), so the real 64-bit body + fixed
 * 8-bit trailer (0x93) start cleanly with the same rule used for Honda V6.
 * Finalizes immediately at bit 72, no terminator needed.
 */
#define subghz_protocol_encoder_common_stop enc_audi_v2__subghz_protocol_encoder_common_stop
#define subghz_protocol_encoder_common_yield enc_audi_v2__subghz_protocol_encoder_common_yield
#define subghz_protocol_encoder_audi_v2_alloc enc_audi_v2__subghz_protocol_encoder_audi_v2_alloc
#define subghz_protocol_encoder_audi_v2_deserialize enc_audi_v2__subghz_protocol_encoder_audi_v2_deserialize
#define subghz_protocol_encoder_audi_v2_free enc_audi_v2__subghz_protocol_encoder_audi_v2_free
#define subghz_protocol_audi_v2 enc_audi_v2__subghz_protocol_audi_v2
#include <lib/subghz/encode_plugin.h>
#include <flipper_application/flipper_application.h>
#include <string.h>
#include <lib/subghz/protocols/audi_v2.h>
#include <lib/subghz/blocks/const.h>
#include <lib/subghz/blocks/decoder.h>
#include <lib/subghz/blocks/encoder.h>
#include <lib/subghz/blocks/generic.h>
#include <lib/subghz/blocks/math.h>
#include <lib/subghz/protocols/common.h>

#define AV2_TS      280
#define AV2_TL      560
#define AV2_PRE     41
#define AV2_BITS    72
#define AV2_TRAILER 0x93U
#define AV2_UPLOAD_CAP (AV2_PRE + 1 + AV2_BITS * 2)

typedef struct SubGhzProtocolEncoderAudiV2 {
    SubGhzProtocolEncoderBase base;
    SubGhzProtocolBlockEncoder encoder;
    SubGhzBlockGeneric generic;
} SubGhzProtocolEncoderAudiV2;

void* subghz_protocol_encoder_audi_v2_alloc(SubGhzEnvironment* environment) {
    UNUSED(environment);
    SubGhzProtocolEncoderAudiV2* instance = malloc(sizeof(SubGhzProtocolEncoderAudiV2));
    instance->base.protocol = &subghz_protocol_audi_v2;
    instance->generic.protocol_name = instance->base.protocol->name;
    instance->encoder.upload = malloc(AV2_UPLOAD_CAP * sizeof(LevelDuration));
    instance->encoder.is_running = false;
    return instance;
}

void subghz_protocol_encoder_audi_v2_free(void* context) {
    furi_assert(context);
    SubGhzProtocolEncoderAudiV2* instance = context;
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
    subghz_protocol_encoder_audi_v2_deserialize(void* context, FlipperFormat* flipper_format) {
    { /* Valkyrie mismatch protection: reject a .sub whose Protocol != this encoder */
        FuriString* _ff_proto = furi_string_alloc();
        flipper_format_rewind(flipper_format);
        bool _ff_match = flipper_format_read_string(flipper_format, "Protocol", _ff_proto) &&
                         furi_string_equal(_ff_proto, ((SubGhzProtocolEncoderBase*)context)->protocol->name);
        furi_string_free(_ff_proto);
        if(!_ff_match) return SubGhzProtocolStatusError;
    }

    furi_assert(context);
    SubGhzProtocolEncoderAudiV2* instance = context;
    SubGhzProtocolStatus ret = SubGhzProtocolStatusError;

    do {
        flipper_format_rewind(flipper_format);
        ret = subghz_block_generic_deserialize(&instance->generic, flipper_format);
        if(ret != SubGhzProtocolStatusOk) break;

        if(instance->generic.data_count_bit != AV2_BITS) {
            ret = SubGhzProtocolStatusErrorParserBitCount;
            break;
        }

        /* 72 bits doesn't fit a uint64_t shifted left by 8 -- extract bit i
         * (i=0..71, MSB-first) from generic.data directly for i<64, and
         * from the fixed trailer byte for i>=64, instead of pre-combining
         * into an overflowing single value. */
        uint64_t gdata = instance->generic.data;

        size_t index = 0;

        bool cur = true;
        for(int i = 0; i < AV2_PRE; i++) {
            instance->encoder.upload[index++] = level_duration_make(cur, AV2_TS);
            cur = !cur;
        }
        /* Preamble-ending long pulse: LongLow (level=false). AV2_PRE is odd
         * so cur is true here, correctly alternating. Its decoded bit is
         * discarded by the decoder; state stays Mid1 (verified no-op). */
        instance->encoder.upload[index++] = level_duration_make(false, AV2_TL);

        bool man_mid1 = true;
        for(int i = 0; i < AV2_BITS; i++) {
            bool v = (i < 64) ? (((gdata >> (63 - i)) & 1) != 0)
                               : (((AV2_TRAILER >> (71 - i)) & 1) != 0);
            if(man_mid1) {
                if(!v) {
                    instance->encoder.upload[index++] = level_duration_make(true, AV2_TL);
                    man_mid1 = false;
                } else {
                    instance->encoder.upload[index++] = level_duration_make(true, AV2_TS);
                    instance->encoder.upload[index++] = level_duration_make(false, AV2_TS);
                    man_mid1 = true;
                }
            } else {
                if(v) {
                    instance->encoder.upload[index++] = level_duration_make(false, AV2_TL);
                    man_mid1 = true;
                } else {
                    instance->encoder.upload[index++] = level_duration_make(false, AV2_TS);
                    instance->encoder.upload[index++] = level_duration_make(true, AV2_TS);
                    man_mid1 = false;
                }
            }
        }

        instance->encoder.size_upload = index;
        instance->encoder.front = 0;
        instance->encoder.repeat = 3;
        instance->encoder.is_running = true;

        ret = SubGhzProtocolStatusOk;
    } while(false);

    return ret;
}

static const SubGhzProtocolEncoder enc_audi_v2_vt = {
    .alloc = subghz_protocol_encoder_audi_v2_alloc,
    .free = subghz_protocol_encoder_audi_v2_free,
    .deserialize = subghz_protocol_encoder_audi_v2_deserialize,
    .stop = subghz_protocol_encoder_common_stop,
    .yield = subghz_protocol_encoder_common_yield,
};

/* Plugin-local protocol object: encoder alloc points base.protocol here. */
const SubGhzProtocol subghz_protocol_audi_v2 = {
    .name = AUDI_V2_PROTOCOL_NAME,
    .type = SubGhzProtocolTypeDynamic,
    .flag = SubGhzProtocolFlag_433 | SubGhzProtocolFlag_315 | SubGhzProtocolFlag_AM |
            SubGhzProtocolFlag_Decodable | SubGhzProtocolFlag_Load | SubGhzProtocolFlag_Save |
            SubGhzProtocolFlag_Send,
    .decoder = NULL,
    .encoder = &enc_audi_v2_vt,
};

static const SubGhzEncodePluginEntry enc_audi_v2_entry = {.name = AUDI_V2_PROTOCOL_NAME, .encoder = &enc_audi_v2_vt};
static const FlipperAppPluginDescriptor enc_audi_v2_descriptor = {.appid = SUBGHZ_ENCODE_PLUGIN_APP_ID, .ep_api_version = SUBGHZ_ENCODE_PLUGIN_API_VERSION, .entry_point = &enc_audi_v2_entry};
const FlipperAppPluginDescriptor* enc_audi_v2_ep(void) { return &enc_audi_v2_descriptor; }
