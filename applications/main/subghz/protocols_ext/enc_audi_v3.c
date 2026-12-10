/* enc_audi_v3.fal : SD encoder for audi_v3 (Valkyrie2.0 2026-12-03).
 *
 * Decode-only (56-bit hop encrypted upstream), so a verbatim replay of the
 * captured 96-bit frame is legitimate. Custom half-bit PWM (not the shared
 * Manchester table): a preamble of >=20 short pulses, then one LONG pulse
 * that both ends the preamble AND directly encodes bit 0 via its own level
 * (bit = level?0:1) -- no pending/discard ambiguity here, unlike BMW V2.
 * Each subsequent bit, starting fresh (half=false), is either one LONG
 * pulse (bit = cur_level?0:1) or a SHORT,SHORT pair (bit = (!cur_level)?0:1,
 * i.e. the opposite of the long option) -- cur_level being whatever level
 * physical alternation forces next. Finalizes immediately at bit 96.
 */
#define subghz_protocol_encoder_common_stop enc_audi_v3__subghz_protocol_encoder_common_stop
#define subghz_protocol_encoder_common_yield enc_audi_v3__subghz_protocol_encoder_common_yield
#define subghz_protocol_encoder_audi_v3_alloc enc_audi_v3__subghz_protocol_encoder_audi_v3_alloc
#define subghz_protocol_encoder_audi_v3_deserialize enc_audi_v3__subghz_protocol_encoder_audi_v3_deserialize
#define subghz_protocol_encoder_audi_v3_free enc_audi_v3__subghz_protocol_encoder_audi_v3_free
#define subghz_protocol_audi_v3 enc_audi_v3__subghz_protocol_audi_v3
#include <lib/subghz/encode_plugin.h>
#include <flipper_application/flipper_application.h>
#include <string.h>
#include <lib/subghz/protocols/audi_v3.h>
#include <lib/subghz/blocks/const.h>
#include <lib/subghz/blocks/decoder.h>
#include <lib/subghz/blocks/encoder.h>
#include <lib/subghz/blocks/generic.h>
#include <lib/subghz/blocks/math.h>
#include <lib/subghz/protocols/common.h>

#define AV3_TS      383
#define AV3_TL      766
#define AV3_PRE     25
#define AV3_BITS    96
#define AV3_UPLOAD_CAP (AV3_PRE + AV3_BITS * 2)

typedef struct SubGhzProtocolEncoderAudiV3 {
    SubGhzProtocolEncoderBase base;
    SubGhzProtocolBlockEncoder encoder;
    SubGhzBlockGeneric generic;
} SubGhzProtocolEncoderAudiV3;

void* subghz_protocol_encoder_audi_v3_alloc(SubGhzEnvironment* environment) {
    UNUSED(environment);
    SubGhzProtocolEncoderAudiV3* instance = malloc(sizeof(SubGhzProtocolEncoderAudiV3));
    instance->base.protocol = &subghz_protocol_audi_v3;
    instance->generic.protocol_name = instance->base.protocol->name;
    instance->encoder.upload = malloc(AV3_UPLOAD_CAP * sizeof(LevelDuration));
    instance->encoder.is_running = false;
    return instance;
}

void subghz_protocol_encoder_audi_v3_free(void* context) {
    furi_assert(context);
    SubGhzProtocolEncoderAudiV3* instance = context;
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
    subghz_protocol_encoder_audi_v3_deserialize(void* context, FlipperFormat* flipper_format) {
    { /* Valkyrie mismatch protection: reject a .sub whose Protocol != this encoder */
        FuriString* _ff_proto = furi_string_alloc();
        flipper_format_rewind(flipper_format);
        bool _ff_match = flipper_format_read_string(flipper_format, "Protocol", _ff_proto) &&
                         furi_string_equal(_ff_proto, ((SubGhzProtocolEncoderBase*)context)->protocol->name);
        furi_string_free(_ff_proto);
        if(!_ff_match) return SubGhzProtocolStatusError;
    }

    furi_assert(context);
    SubGhzProtocolEncoderAudiV3* instance = context;
    SubGhzProtocolStatus ret = SubGhzProtocolStatusError;

    do {
        flipper_format_rewind(flipper_format);
        ret = subghz_block_generic_deserialize(&instance->generic, flipper_format);
        if(ret != SubGhzProtocolStatusOk) break;

        uint32_t cnt = instance->generic.cnt;
        uint32_t chk = 0;
        flipper_format_rewind(flipper_format);
        flipper_format_read_uint32(flipper_format, "Chk", &chk, 1);
        uint64_t data = instance->generic.data; /* top 64 bits: button(8) | hop(56) */

        /* 96 bits doesn't fit a uint64_t -- bit i (i=0..95, MSB-first) comes
         * from data for i<64, from cnt (24 bits) for 64<=i<88, from chk (8
         * bits) for i>=88. */
#define AV3_BIT(i) \
    ((i) < 64 ? (((data >> (63 - (i))) & 1) != 0) \
              : ((i) < 88 ? (((cnt >> (87 - (i))) & 1) != 0) \
                          : (((chk >> (95 - (i))) & 1) != 0)))

        bool v0 = AV3_BIT(0);

        size_t index = 0;

        /* Preamble ends at level=v0 (AV3_PRE is odd, starting at v0 itself
         * lands back on v0 after the last pulse since it toggles an even
         * number of times before that final, untoggled emission) so the
         * opening long pulse (level=!v0) alternates correctly and directly
         * encodes bit 0 = v0. */
        bool pre_level = v0;
        for(int i = 0; i < AV3_PRE; i++) {
            instance->encoder.upload[index++] = level_duration_make(pre_level, AV3_TS);
            pre_level = !pre_level;
        }
        instance->encoder.upload[index++] = level_duration_make(!v0, AV3_TL);
        bool cur_level = v0; /* next pulse must alternate from the opening long (!v0) */

        for(int i = 1; i < AV3_BITS; i++) {
            bool v = AV3_BIT(i);
            bool long_bit = cur_level ? 0 : 1; /* bit = cur_level?0:1 */
            if(v == long_bit) {
                instance->encoder.upload[index++] = level_duration_make(cur_level, AV3_TL);
                cur_level = !cur_level;
            } else {
                instance->encoder.upload[index++] = level_duration_make(cur_level, AV3_TS);
                instance->encoder.upload[index++] = level_duration_make(!cur_level, AV3_TS);
                /* cur_level unchanged */
            }
        }

        instance->encoder.size_upload = index;
        instance->encoder.front = 0;
        instance->encoder.repeat = 3;
        instance->encoder.is_running = true;

        ret = SubGhzProtocolStatusOk;
    } while(false);
#undef AV3_BIT

    return ret;
}

static const SubGhzProtocolEncoder enc_audi_v3_vt = {
    .alloc = subghz_protocol_encoder_audi_v3_alloc,
    .free = subghz_protocol_encoder_audi_v3_free,
    .deserialize = subghz_protocol_encoder_audi_v3_deserialize,
    .stop = subghz_protocol_encoder_common_stop,
    .yield = subghz_protocol_encoder_common_yield,
};

/* Plugin-local protocol object: encoder alloc points base.protocol here. */
const SubGhzProtocol subghz_protocol_audi_v3 = {
    .name = AUDI_V3_PROTOCOL_NAME,
    .type = SubGhzProtocolTypeDynamic,
    .flag = SubGhzProtocolFlag_433 | SubGhzProtocolFlag_315 | SubGhzProtocolFlag_FM |
            SubGhzProtocolFlag_Decodable | SubGhzProtocolFlag_Load | SubGhzProtocolFlag_Save |
            SubGhzProtocolFlag_Send,
    .decoder = NULL,
    .encoder = &enc_audi_v3_vt,
};

static const SubGhzEncodePluginEntry enc_audi_v3_entry = {.name = AUDI_V3_PROTOCOL_NAME, .encoder = &enc_audi_v3_vt};
static const FlipperAppPluginDescriptor enc_audi_v3_descriptor = {.appid = SUBGHZ_ENCODE_PLUGIN_APP_ID, .ep_api_version = SUBGHZ_ENCODE_PLUGIN_API_VERSION, .entry_point = &enc_audi_v3_entry};
const FlipperAppPluginDescriptor* enc_audi_v3_ep(void) { return &enc_audi_v3_descriptor; }
