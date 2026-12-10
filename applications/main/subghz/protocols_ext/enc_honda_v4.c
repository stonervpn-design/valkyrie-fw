/* enc_honda_v4.fal : SD encoder for honda_v4 (Valkyrie2.0 2026-12-03).
 *
 * Decode-only (the rolling portion is opaque upstream, nothing to crack),
 * so a verbatim replay of the already-captured 51-bit frame is legitimate
 * and sufficient. serialize() writes the full generic.data (51 bits).
 *
 * This is plain PWM, not Manchester: each bit is one LOW pulse whose
 * DURATION carries the value (te_short=750 -> 0, te_long=1100 -> 1),
 * followed by one HIGH "clocking" pulse whose own duration the decoder
 * never checks. Preamble is >=3 cycles of ~1500us LOW/HIGH pairs, then
 * the frame's first bit begins immediately -- the decoder finalizes the
 * instant bit 51 is clocked in, no terminator gap needed.
 */
#define subghz_protocol_encoder_common_stop enc_honda_v4__subghz_protocol_encoder_common_stop
#define subghz_protocol_encoder_common_yield enc_honda_v4__subghz_protocol_encoder_common_yield
#define subghz_protocol_encoder_honda_v4_alloc enc_honda_v4__subghz_protocol_encoder_honda_v4_alloc
#define subghz_protocol_encoder_honda_v4_deserialize enc_honda_v4__subghz_protocol_encoder_honda_v4_deserialize
#define subghz_protocol_encoder_honda_v4_free enc_honda_v4__subghz_protocol_encoder_honda_v4_free
#define subghz_protocol_honda_v4 enc_honda_v4__subghz_protocol_honda_v4
#include <lib/subghz/encode_plugin.h>
#include <flipper_application/flipper_application.h>
#include <string.h>
#include <lib/subghz/protocols/honda_v4.h>
#include <lib/subghz/blocks/const.h>
#include <lib/subghz/blocks/decoder.h>
#include <lib/subghz/blocks/encoder.h>
#include <lib/subghz/blocks/generic.h>
#include <lib/subghz/blocks/math.h>
#include <lib/subghz/protocols/common.h>

#define HV4_TS      750
#define HV4_TL      1100
#define HV4_PRE     1500
#define HV4_BITS    51
#define HV4_PRE_CYC 3
#define HV4_UPLOAD_CAP (HV4_PRE_CYC * 2 + HV4_BITS * 2 + 2)

typedef struct SubGhzProtocolEncoderHondaV4 {
    SubGhzProtocolEncoderBase base;
    SubGhzProtocolBlockEncoder encoder;
    SubGhzBlockGeneric generic;
} SubGhzProtocolEncoderHondaV4;

void* subghz_protocol_encoder_honda_v4_alloc(SubGhzEnvironment* environment) {
    UNUSED(environment);
    SubGhzProtocolEncoderHondaV4* instance = malloc(sizeof(SubGhzProtocolEncoderHondaV4));
    instance->base.protocol = &subghz_protocol_honda_v4;
    instance->generic.protocol_name = instance->base.protocol->name;
    instance->encoder.upload = malloc(HV4_UPLOAD_CAP * sizeof(LevelDuration));
    instance->encoder.is_running = false;
    return instance;
}

void subghz_protocol_encoder_honda_v4_free(void* context) {
    furi_assert(context);
    SubGhzProtocolEncoderHondaV4* instance = context;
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
    subghz_protocol_encoder_honda_v4_deserialize(void* context, FlipperFormat* flipper_format) {
    { /* Valkyrie mismatch protection: reject a .sub whose Protocol != this encoder */
        FuriString* _ff_proto = furi_string_alloc();
        flipper_format_rewind(flipper_format);
        bool _ff_match = flipper_format_read_string(flipper_format, "Protocol", _ff_proto) &&
                         furi_string_equal(_ff_proto, ((SubGhzProtocolEncoderBase*)context)->protocol->name);
        furi_string_free(_ff_proto);
        if(!_ff_match) return SubGhzProtocolStatusError;
    }

    furi_assert(context);
    SubGhzProtocolEncoderHondaV4* instance = context;
    SubGhzProtocolStatus ret = SubGhzProtocolStatusError;

    do {
        flipper_format_rewind(flipper_format);
        ret = subghz_block_generic_deserialize(&instance->generic, flipper_format);
        if(ret != SubGhzProtocolStatusOk) break;

        if(instance->generic.data_count_bit != HV4_BITS) {
            ret = SubGhzProtocolStatusErrorParserBitCount;
            break;
        }

        uint64_t data = instance->generic.data;
        size_t index = 0;

        for(int i = 0; i < HV4_PRE_CYC; i++) {
            instance->encoder.upload[index++] = level_duration_make(false, HV4_PRE);
            instance->encoder.upload[index++] = level_duration_make(true, HV4_PRE);
        }

        for(int i = 0; i < HV4_BITS; i++) {
            bool v = ((data >> (HV4_BITS - 1 - i)) & 1) != 0;
            instance->encoder.upload[index++] = level_duration_make(false, v ? HV4_TL : HV4_TS);
            instance->encoder.upload[index++] = level_duration_make(true, HV4_TS);
        }

        instance->encoder.size_upload = index;
        instance->encoder.front = 0;
        instance->encoder.repeat = 3;
        instance->encoder.is_running = true;

        ret = SubGhzProtocolStatusOk;
    } while(false);

    return ret;
}

static const SubGhzProtocolEncoder enc_honda_v4_vt = {
    .alloc = subghz_protocol_encoder_honda_v4_alloc,
    .free = subghz_protocol_encoder_honda_v4_free,
    .deserialize = subghz_protocol_encoder_honda_v4_deserialize,
    .stop = subghz_protocol_encoder_common_stop,
    .yield = subghz_protocol_encoder_common_yield,
};

/* Plugin-local protocol object: encoder alloc points base.protocol here. */
const SubGhzProtocol subghz_protocol_honda_v4 = {
    .name = HONDA_V4_PROTOCOL_NAME,
    .type = SubGhzProtocolTypeDynamic,
    .flag = SubGhzProtocolFlag_433 | SubGhzProtocolFlag_315 | SubGhzProtocolFlag_AM |
            SubGhzProtocolFlag_Decodable | SubGhzProtocolFlag_Load | SubGhzProtocolFlag_Save |
            SubGhzProtocolFlag_Send,
    .decoder = NULL,
    .encoder = &enc_honda_v4_vt,
};

static const SubGhzEncodePluginEntry enc_honda_v4_entry = {.name = HONDA_V4_PROTOCOL_NAME, .encoder = &enc_honda_v4_vt};
static const FlipperAppPluginDescriptor enc_honda_v4_descriptor = {.appid = SUBGHZ_ENCODE_PLUGIN_APP_ID, .ep_api_version = SUBGHZ_ENCODE_PLUGIN_API_VERSION, .entry_point = &enc_honda_v4_entry};
const FlipperAppPluginDescriptor* enc_honda_v4_ep(void) { return &enc_honda_v4_descriptor; }
