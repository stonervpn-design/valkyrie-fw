/* enc_freezer.fal : SD encoder for freezer (fixed-code 24-bit PWM). Valkyrie 2026-11-25.
 * Ported from RogueMaster freezer.c via KaraZajac/KAT (BSD-3-Clause, .kara). */
/* plugin-unique globals (fbt also links plugin sources into firmware.elf) */
#define subghz_protocol_encoder_common_alloc enc_freezer__subghz_protocol_encoder_common_alloc
#define subghz_protocol_encoder_common_free enc_freezer__subghz_protocol_encoder_common_free
#define subghz_protocol_encoder_common_yield enc_freezer__subghz_protocol_encoder_common_yield
#define subghz_protocol_encoder_freezer_alloc enc_freezer__subghz_protocol_encoder_freezer_alloc
#define subghz_protocol_encoder_freezer_deserialize enc_freezer__subghz_protocol_encoder_freezer_deserialize
#define subghz_protocol_encoder_freezer_stop enc_freezer__subghz_protocol_encoder_freezer_stop
#define subghz_protocol_freezer enc_freezer__subghz_protocol_freezer
#include <lib/subghz/encode_plugin.h>
#include <flipper_application/flipper_application.h>
#include <string.h>
#include <lib/subghz/protocols/freezer.h>
#include <lib/subghz/blocks/const.h>
#include <lib/subghz/blocks/decoder.h>
#include <lib/subghz/blocks/encoder.h>
#include <lib/subghz/blocks/generic.h>
#include <lib/subghz/blocks/math.h>
#include <lib/subghz/protocols/common.h>

struct SubGhzProtocolEncoderFreezer {
    SubGhzProtocolEncoderBase base;

    SubGhzProtocolBlockEncoder encoder;
    SubGhzBlockGeneric generic;
};

static const SubGhzBlockConst subghz_protocol_freezer_const = {
    .te_short = 250,
    .te_long = 500,
    .te_delta = 120,
    .min_count_bit_for_found = 24,
};

static void subghz_protocol_encoder_freezer_get_upload(SubGhzProtocolEncoderFreezer* instance);

static void subghz_protocol_encoder_freezer_get_upload(SubGhzProtocolEncoderFreezer* instance) {
    furi_assert(instance);
    size_t index = 0;

    // The lone short high the decoder steps over before the first cell.
    instance->encoder.upload[index++] =
        level_duration_make(true, (uint32_t)subghz_protocol_freezer_const.te_short);

    for(uint8_t i = instance->generic.data_count_bit; i > 0; i--) {
        if(bit_read(instance->generic.data, i - 1)) {
            // Bit 1: short low then long high
            instance->encoder.upload[index++] =
                level_duration_make(false, (uint32_t)subghz_protocol_freezer_const.te_short);
            instance->encoder.upload[index++] =
                level_duration_make(true, (uint32_t)subghz_protocol_freezer_const.te_long);
        } else {
            // Bit 0: long low then short high
            instance->encoder.upload[index++] =
                level_duration_make(false, (uint32_t)subghz_protocol_freezer_const.te_long);
            instance->encoder.upload[index++] =
                level_duration_make(true, (uint32_t)subghz_protocol_freezer_const.te_short);
        }
    }

    // End-of-frame carrier-off gap (36 * te_short).
    instance->encoder.upload[index++] =
        level_duration_make(false, (uint32_t)subghz_protocol_freezer_const.te_short * 36);

    instance->encoder.size_upload = index;
}

/* vendored from lib/subghz/protocols/common.c (not exported) */
void subghz_protocol_encoder_common_free(void* context) {
    furi_assert(context);
    SubGhzProtocolEncoderCommon* instance = context;
    free(instance->encoder.upload);
    free(instance);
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

/* vendored from lib/subghz/protocols/common.c (not exported) */
void* subghz_protocol_encoder_common_alloc(
    size_t instance_size,
    const SubGhzProtocol* protocol,
    size_t repeat,
    size_t size_upload) {
    SubGhzProtocolEncoderCommonGeneric* instance = malloc(instance_size);
    instance->common.base.protocol = protocol;
    instance->generic.protocol_name = protocol->name;
    instance->common.encoder.repeat = repeat;
    instance->common.encoder.size_upload = size_upload;
    instance->common.encoder.upload = malloc(size_upload * sizeof(LevelDuration));
    instance->common.encoder.is_running = false;
    return instance;
}

void* subghz_protocol_encoder_freezer_alloc(SubGhzEnvironment* environment) {
    UNUSED(environment);
    return subghz_protocol_encoder_common_alloc(
        sizeof(SubGhzProtocolEncoderFreezer), &subghz_protocol_freezer, 3, 64);
}

SubGhzProtocolStatus
    subghz_protocol_encoder_freezer_deserialize(void* context, FlipperFormat* flipper_format) {
    { /* Valkyrie mismatch protection: reject a .sub whose Protocol != this encoder */
        FuriString* _ff_proto = furi_string_alloc();
        flipper_format_rewind(flipper_format);
        bool _ff_match = flipper_format_read_string(flipper_format, "Protocol", _ff_proto) &&
                         furi_string_equal(_ff_proto, ((SubGhzProtocolEncoderBase*)context)->protocol->name);
        furi_string_free(_ff_proto);
        if(!_ff_match) return SubGhzProtocolStatusError;
    }

    furi_assert(context);
    SubGhzProtocolEncoderFreezer* instance = context;
    SubGhzProtocolStatus ret = SubGhzProtocolStatusError;
    do {
        ret = subghz_block_generic_deserialize_check_count_bit(
            &instance->generic,
            flipper_format,
            subghz_protocol_freezer_const.min_count_bit_for_found);
        if(ret != SubGhzProtocolStatusOk) {
            break;
        }

        flipper_format_read_uint32(
            flipper_format, "Repeat", (uint32_t*)&instance->encoder.repeat, 1);

        subghz_protocol_encoder_freezer_get_upload(instance);
        instance->encoder.front = 0;
        instance->encoder.is_running = true;
    } while(false);

    return ret;
}

void subghz_protocol_encoder_freezer_stop(void* context) {
    SubGhzProtocolEncoderFreezer* instance = context;
    instance->encoder.is_running = false;
    instance->encoder.front = 0;
}

static const SubGhzProtocolEncoder enc_freezer_vt = {
    .alloc = subghz_protocol_encoder_freezer_alloc,
    .free = subghz_protocol_encoder_common_free,
    .deserialize = subghz_protocol_encoder_freezer_deserialize,
    .stop = subghz_protocol_encoder_freezer_stop,
    .yield = subghz_protocol_encoder_common_yield,
};

/* Plugin-local protocol object: encoder alloc points base.protocol here. */
const SubGhzProtocol subghz_protocol_freezer = {
    .name = SUBGHZ_PROTOCOL_FREEZER_NAME,
    .type = SubGhzProtocolTypeStatic,
    .flag = SubGhzProtocolFlag_433 | SubGhzProtocolFlag_AM | SubGhzProtocolFlag_Decodable |
            SubGhzProtocolFlag_Load | SubGhzProtocolFlag_Save | SubGhzProtocolFlag_Send,
    .decoder = NULL,
    .encoder = &enc_freezer_vt,
};

static const SubGhzEncodePluginEntry enc_freezer_entry = {.name = SUBGHZ_PROTOCOL_FREEZER_NAME, .encoder = &enc_freezer_vt};
static const FlipperAppPluginDescriptor enc_freezer_descriptor = {.appid = SUBGHZ_ENCODE_PLUGIN_APP_ID, .ep_api_version = SUBGHZ_ENCODE_PLUGIN_API_VERSION, .entry_point = &enc_freezer_entry};
const FlipperAppPluginDescriptor* enc_freezer_ep(void) { return &enc_freezer_descriptor; }
