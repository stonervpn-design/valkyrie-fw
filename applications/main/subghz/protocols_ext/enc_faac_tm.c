/* enc_faac_tm.fal : SD encoder for Faac TM (12-bit static DIP, AM 433/868). */
/* plugin-unique globals (fbt also links plugin sources into firmware.elf) */
#define subghz_protocol_encoder_common_alloc enc_faac_tm__subghz_protocol_encoder_common_alloc
#define subghz_protocol_encoder_common_deserialize enc_faac_tm__subghz_protocol_encoder_common_deserialize
#define subghz_protocol_encoder_common_free enc_faac_tm__subghz_protocol_encoder_common_free
#define subghz_protocol_encoder_common_stop enc_faac_tm__subghz_protocol_encoder_common_stop
#define subghz_protocol_encoder_common_yield enc_faac_tm__subghz_protocol_encoder_common_yield
#define subghz_protocol_encoder_faac_tm_alloc enc_faac_tm__subghz_protocol_encoder_faac_tm_alloc
#define subghz_protocol_encoder_faac_tm_deserialize enc_faac_tm__subghz_protocol_encoder_faac_tm_deserialize
#define subghz_protocol_faac_tm enc_faac_tm__subghz_protocol_faac_tm
#include <lib/subghz/encode_plugin.h>
#include <flipper_application/flipper_application.h>
#include <string.h>
#include <lib/subghz/protocols/faac_tm.h>
#include <lib/subghz/blocks/const.h>
#include <lib/subghz/blocks/decoder.h>
#include <lib/subghz/blocks/encoder.h>
#include <lib/subghz/blocks/generic.h>
#include <lib/subghz/blocks/math.h>
#include <lib/subghz/protocols/common.h>

#define TAG "SubGhzProtocolFaacTm"

#define FAAC_TM_HEADER_TE 35
#define FAAC_TM_TE_MIN    100
#define FAAC_TM_TE_MAX    1000

struct SubGhzProtocolEncoderFaacTm {
    SubGhzProtocolEncoderBase base;

    SubGhzProtocolBlockEncoder encoder;
    SubGhzBlockGeneric generic;

    uint32_t te;
};

static const SubGhzBlockConst subghz_protocol_faac_tm_const = {
    .te_short = 400,
    .te_long = 800,
    .te_delta = 120,
    .min_count_bit_for_found = 12,
};

static bool subghz_protocol_encoder_faac_tm_get_upload(struct SubGhzProtocolEncoderFaacTm* instance) {
    furi_assert(instance);
    size_t index = 0;
    size_t size_upload = (instance->generic.data_count_bit * 2) + 2;
    if(size_upload > instance->encoder.size_upload) {
        FURI_LOG_E(TAG, "Size upload exceeds allocated encoder buffer.");
        return false;
    } else {
        instance->encoder.size_upload = size_upload;
    }
    //Send header (35 Te low gap)
    instance->encoder.upload[index++] =
        level_duration_make(false, instance->te * FAAC_TM_HEADER_TE);
    //Send start bit (Te high)
    instance->encoder.upload[index++] = level_duration_make(true, instance->te);
    //Send key data
    for(uint8_t i = instance->generic.data_count_bit; i > 0; i--) {
        if(bit_read(instance->generic.data, i - 1)) {
            //bit 1 : Te low, 2Te high
            instance->encoder.upload[index++] = level_duration_make(false, instance->te);
            instance->encoder.upload[index++] = level_duration_make(true, instance->te * 2);
        } else {
            //bit 0 : 2Te low, Te high
            instance->encoder.upload[index++] = level_duration_make(false, instance->te * 2);
            instance->encoder.upload[index++] = level_duration_make(true, instance->te);
        }
    }
    return true;
}

/* vendored from lib/subghz/protocols/common.c (not exported) */
void subghz_protocol_encoder_common_free(void* context) {
    furi_assert(context);
    SubGhzProtocolEncoderCommon* instance = context;
    free(instance->encoder.upload);
    free(instance);
}

void subghz_protocol_encoder_common_stop(void* context) {
    SubGhzProtocolEncoderCommon* instance = context;
    instance->encoder.is_running = false;
}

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

void* subghz_protocol_encoder_common_alloc(
    size_t instance_size,
    const SubGhzProtocol* protocol,
    size_t repeat,
    size_t size_upload) {
    SubGhzProtocolEncoderCommonGeneric* instance = malloc(instance_size);
    furi_check(instance);
    instance->common.base.protocol = protocol;
    instance->generic.protocol_name = protocol->name;
    instance->common.encoder.repeat = repeat;
    instance->common.encoder.size_upload = size_upload;
    instance->common.encoder.upload = malloc(size_upload * sizeof(LevelDuration));
    instance->common.encoder.is_running = false;
    return instance;
}

void* subghz_protocol_encoder_faac_tm_alloc(SubGhzEnvironment* environment) {
    UNUSED(environment);
    return subghz_protocol_encoder_common_alloc(
        sizeof(struct SubGhzProtocolEncoderFaacTm), &subghz_protocol_faac_tm, 3, 52);
}

SubGhzProtocolStatus
    subghz_protocol_encoder_faac_tm_deserialize(void* context, FlipperFormat* flipper_format) {
    furi_assert(context);
    struct SubGhzProtocolEncoderFaacTm* instance = context;

    { /* Valkyrie mismatch protection: reject a .sub whose Protocol != this encoder */
        FuriString* _ff_proto = furi_string_alloc();
        flipper_format_rewind(flipper_format);
        bool _ff_match = flipper_format_read_string(flipper_format, "Protocol", _ff_proto) &&
                         furi_string_equal(
                             _ff_proto, ((SubGhzProtocolEncoderBase*)context)->protocol->name);
        furi_string_free(_ff_proto);
        if(!_ff_match) return SubGhzProtocolStatusError;
    }

    SubGhzProtocolStatus res = subghz_block_generic_deserialize_check_count_bit(
        &instance->generic, flipper_format, subghz_protocol_faac_tm_const.min_count_bit_for_found);
    if(res != SubGhzProtocolStatusOk) {
        FURI_LOG_E(TAG, "Deserialize error");
        return res;
    }

    /* TE optional: a file without a usable one is sent at the nominal rate. */
    uint32_t te = 0;
    instance->te = subghz_protocol_faac_tm_const.te_short;
    if(flipper_format_rewind(flipper_format) &&
       flipper_format_read_uint32(flipper_format, "TE", &te, 1) && (te > FAAC_TM_TE_MIN) &&
       (te < FAAC_TM_TE_MAX)) {
        instance->te = te;
    }

    flipper_format_read_uint32(flipper_format, "Repeat", (uint32_t*)&instance->encoder.repeat, 1);

    if(!subghz_protocol_encoder_faac_tm_get_upload(instance)) {
        return SubGhzProtocolStatusErrorEncoderGetUpload;
    }
    instance->encoder.is_running = true;
    return SubGhzProtocolStatusOk;
}

static const SubGhzProtocolEncoder enc_faac_tm_vt = {
    .alloc = subghz_protocol_encoder_faac_tm_alloc,
    .free = subghz_protocol_encoder_common_free,
    .deserialize = subghz_protocol_encoder_faac_tm_deserialize,
    .stop = subghz_protocol_encoder_common_stop,
    .yield = subghz_protocol_encoder_common_yield,
};

/* Plugin-local protocol object: encoder alloc points base.protocol here. */
const SubGhzProtocol subghz_protocol_faac_tm = {
    .name = SUBGHZ_PROTOCOL_FAAC_TM_NAME,
    .type = SubGhzProtocolTypeStatic,
    .flag = SubGhzProtocolFlag_433 | SubGhzProtocolFlag_868 | SubGhzProtocolFlag_AM |
            SubGhzProtocolFlag_Decodable | SubGhzProtocolFlag_Load | SubGhzProtocolFlag_Save |
            SubGhzProtocolFlag_Send,
    .decoder = NULL,
    .encoder = &enc_faac_tm_vt,
};

static const SubGhzEncodePluginEntry enc_faac_tm_entry = {
    .name = SUBGHZ_PROTOCOL_FAAC_TM_NAME,
    .encoder = &enc_faac_tm_vt};
static const FlipperAppPluginDescriptor enc_faac_tm_descriptor = {
    .appid = SUBGHZ_ENCODE_PLUGIN_APP_ID,
    .ep_api_version = SUBGHZ_ENCODE_PLUGIN_API_VERSION,
    .entry_point = &enc_faac_tm_entry};
const FlipperAppPluginDescriptor* enc_faac_tm_ep(void) {
    return &enc_faac_tm_descriptor;
}
