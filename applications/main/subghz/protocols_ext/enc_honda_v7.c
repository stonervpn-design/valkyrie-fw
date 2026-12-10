/* enc_honda_v7.fal : SD encoder for honda_v7 (Valkyrie2.0 2026-12-03).
 *
 * Decode-only (rolling counter opaque upstream), so a verbatim replay of
 * the 88-bit frame is legitimate. Plain OOK PWM: each bit is a HIGH+LOW
 * pair, both pulses SHORT (250us) for 0, both LONG (480us) for 1. Frame
 * bytes are natural (MSB-first); generic.data=nat[0..7], Tail=nat[8..10].
 * Preamble is >=20 short-short pairs; an invalid (non-short/non-long) LOW
 * cleanly starts the data phase at bit 0. Finalizes immediately at bit 88,
 * no terminator needed.
 */
#define subghz_protocol_encoder_common_stop enc_honda_v7__subghz_protocol_encoder_common_stop
#define subghz_protocol_encoder_common_yield enc_honda_v7__subghz_protocol_encoder_common_yield
#define subghz_protocol_encoder_honda_v7_alloc enc_honda_v7__subghz_protocol_encoder_honda_v7_alloc
#define subghz_protocol_encoder_honda_v7_deserialize enc_honda_v7__subghz_protocol_encoder_honda_v7_deserialize
#define subghz_protocol_encoder_honda_v7_free enc_honda_v7__subghz_protocol_encoder_honda_v7_free
#define subghz_protocol_honda_v7 enc_honda_v7__subghz_protocol_honda_v7
#include <lib/subghz/encode_plugin.h>
#include <flipper_application/flipper_application.h>
#include <string.h>
#include <lib/subghz/protocols/honda_v7.h>
#include <lib/subghz/blocks/const.h>
#include <lib/subghz/blocks/decoder.h>
#include <lib/subghz/blocks/encoder.h>
#include <lib/subghz/blocks/generic.h>
#include <lib/subghz/blocks/math.h>
#include <lib/subghz/protocols/common.h>

#define HV7_TS      250
#define HV7_TL      480
#define HV7_BITS    88
#define HV7_PRE     20
#define HV7_UPLOAD_CAP (HV7_PRE * 2 + 2 + HV7_BITS * 2)

typedef struct SubGhzProtocolEncoderHondaV7 {
    SubGhzProtocolEncoderBase base;
    SubGhzProtocolBlockEncoder encoder;
    SubGhzBlockGeneric generic;
} SubGhzProtocolEncoderHondaV7;

void* subghz_protocol_encoder_honda_v7_alloc(SubGhzEnvironment* environment) {
    UNUSED(environment);
    SubGhzProtocolEncoderHondaV7* instance = malloc(sizeof(SubGhzProtocolEncoderHondaV7));
    instance->base.protocol = &subghz_protocol_honda_v7;
    instance->generic.protocol_name = instance->base.protocol->name;
    instance->encoder.upload = malloc(HV7_UPLOAD_CAP * sizeof(LevelDuration));
    instance->encoder.is_running = false;
    return instance;
}

void subghz_protocol_encoder_honda_v7_free(void* context) {
    furi_assert(context);
    SubGhzProtocolEncoderHondaV7* instance = context;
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
    subghz_protocol_encoder_honda_v7_deserialize(void* context, FlipperFormat* flipper_format) {
    { /* Valkyrie mismatch protection: reject a .sub whose Protocol != this encoder */
        FuriString* _ff_proto = furi_string_alloc();
        flipper_format_rewind(flipper_format);
        bool _ff_match = flipper_format_read_string(flipper_format, "Protocol", _ff_proto) &&
                         furi_string_equal(_ff_proto, ((SubGhzProtocolEncoderBase*)context)->protocol->name);
        furi_string_free(_ff_proto);
        if(!_ff_match) return SubGhzProtocolStatusError;
    }

    furi_assert(context);
    SubGhzProtocolEncoderHondaV7* instance = context;
    SubGhzProtocolStatus ret = SubGhzProtocolStatusError;

    do {
        flipper_format_rewind(flipper_format);
        ret = subghz_block_generic_deserialize(&instance->generic, flipper_format);
        if(ret != SubGhzProtocolStatusOk) break;

        if(instance->generic.data_count_bit != HV7_BITS) {
            ret = SubGhzProtocolStatusErrorParserBitCount;
            break;
        }

        uint32_t tail = 0;
        flipper_format_rewind(flipper_format);
        flipper_format_read_uint32(flipper_format, "Tail", &tail, 1);

        uint8_t nat[11];
        uint64_t data = instance->generic.data;
        for(int i = 0; i < 8; i++) nat[i] = (uint8_t)((data >> (56 - i * 8)) & 0xFF);
        nat[8] = (uint8_t)((tail >> 16) & 0xFF);
        nat[9] = (uint8_t)((tail >> 8) & 0xFF);
        nat[10] = (uint8_t)(tail & 0xFF);

        size_t index = 0;

        for(int i = 0; i < HV7_PRE; i++) {
            instance->encoder.upload[index++] = level_duration_make(true, HV7_TS);
            instance->encoder.upload[index++] = level_duration_make(false, HV7_TS);
        }
        /* Transition: any HIGH, then an unambiguously invalid LOW -- cleanly
         * starts the data phase at bit 0. */
        instance->encoder.upload[index++] = level_duration_make(true, HV7_TS);
        instance->encoder.upload[index++] = level_duration_make(false, 5000);

        for(int i = 0; i < HV7_BITS; i++) {
            int byte_i = i / 8;
            int bit_i = 7 - (i % 8);
            bool v = ((nat[byte_i] >> bit_i) & 1) != 0;
            uint32_t te = v ? HV7_TL : HV7_TS;
            instance->encoder.upload[index++] = level_duration_make(true, te);
            instance->encoder.upload[index++] = level_duration_make(false, te);
        }

        instance->encoder.size_upload = index;
        instance->encoder.front = 0;
        instance->encoder.repeat = 3;
        instance->encoder.is_running = true;

        ret = SubGhzProtocolStatusOk;
    } while(false);

    return ret;
}

static const SubGhzProtocolEncoder enc_honda_v7_vt = {
    .alloc = subghz_protocol_encoder_honda_v7_alloc,
    .free = subghz_protocol_encoder_honda_v7_free,
    .deserialize = subghz_protocol_encoder_honda_v7_deserialize,
    .stop = subghz_protocol_encoder_common_stop,
    .yield = subghz_protocol_encoder_common_yield,
};

/* Plugin-local protocol object: encoder alloc points base.protocol here. */
const SubGhzProtocol subghz_protocol_honda_v7 = {
    .name = HONDA_V7_PROTOCOL_NAME,
    .type = SubGhzProtocolTypeDynamic,
    .flag = SubGhzProtocolFlag_433 | SubGhzProtocolFlag_315 | SubGhzProtocolFlag_AM |
            SubGhzProtocolFlag_Decodable | SubGhzProtocolFlag_Load | SubGhzProtocolFlag_Save |
            SubGhzProtocolFlag_Send,
    .decoder = NULL,
    .encoder = &enc_honda_v7_vt,
};

static const SubGhzEncodePluginEntry enc_honda_v7_entry = {.name = HONDA_V7_PROTOCOL_NAME, .encoder = &enc_honda_v7_vt};
static const FlipperAppPluginDescriptor enc_honda_v7_descriptor = {.appid = SUBGHZ_ENCODE_PLUGIN_APP_ID, .ep_api_version = SUBGHZ_ENCODE_PLUGIN_API_VERSION, .entry_point = &enc_honda_v7_entry};
const FlipperAppPluginDescriptor* enc_honda_v7_ep(void) { return &enc_honda_v7_descriptor; }
