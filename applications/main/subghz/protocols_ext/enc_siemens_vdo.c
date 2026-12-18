/* enc_siemens_vdo.fal : SD encoder for siemens_vdo — exact-frame REPLAY.
 *
 * Siemens 5WY72XX (DaimlerChrysler SKREEK) carries a 32-bit rolling authenticator
 * in payload bytes 7..10 whose cipher is not reversed (rtl_433 and KAT treat it as
 * opaque). We therefore cannot forge a valid next-counter frame, so this encoder
 * faithfully RE-TRANSMITS the captured frame — same serial, counter, encrypted
 * bytes and XOR check — as clean OOK Manchester-zerobit at 220us (the frame the
 * noisy capture carried, regenerated cleanly). No counter roll, no button change,
 * no checksum recompute: any of those would invalidate the unknown authenticator.
 */
/* plugin-unique globals (fbt also links plugin sources into firmware.elf) */
#define subghz_protocol_encoder_common_free enc_siemens_vdo__subghz_protocol_encoder_common_free
#define subghz_protocol_encoder_common_stop enc_siemens_vdo__subghz_protocol_encoder_common_stop
#define subghz_protocol_encoder_common_yield enc_siemens_vdo__subghz_protocol_encoder_common_yield
#define subghz_protocol_encoder_siemens_vdo_alloc \
    enc_siemens_vdo__subghz_protocol_encoder_siemens_vdo_alloc
#define subghz_protocol_encoder_siemens_vdo_deserialize \
    enc_siemens_vdo__subghz_protocol_encoder_siemens_vdo_deserialize
#define subghz_protocol_siemens_vdo enc_siemens_vdo__subghz_protocol_siemens_vdo
#include <lib/subghz/encode_plugin.h>
#include <flipper_application/flipper_application.h>
#include <string.h>
#include <lib/subghz/protocols/siemens_vdo.h>
#include <lib/subghz/protocols/pp_auto_common.h>
#include <lib/subghz/blocks/const.h>
#include <lib/subghz/blocks/decoder.h>
#include <lib/subghz/blocks/encoder.h>
#include <lib/subghz/blocks/generic.h>
#include <lib/subghz/protocols/common.h>
#include <furi_hal_subghz.h>

#define TAG "SubGhzProtocolSiemensVdo"
#define SIEMENS_TE 220
#define SIEMENS_TX_REPEATS 4
#define SIEMENS_PREAMBLE_PAIRS 8
#define SIEMENS_PAYLOAD_BYTES 12
#define SIEMENS_SYNC 0x6001U
/* preamble(8) + sync(16) + payload(96) = 120 bits x 2 LevelDuration + 1 gap */
#define SIEMENS_UPLOAD_MAX 320

struct SubGhzProtocolEncoderSiemensVdo {
    SubGhzProtocolEncoderBase base;

    SubGhzProtocolBlockEncoder encoder;
    SubGhzBlockGeneric generic;
    uint32_t serial_full; /* b0..b3 (the ID), from the "Serial" field */
};

static const SubGhzBlockConst subghz_protocol_siemens_vdo_enc_const = {
    .te_short = SIEMENS_TE,
    .te_long = 2 * SIEMENS_TE,
    .te_delta = 100,
    .min_count_bit_for_found = 96,
};

static bool subghz_protocol_encoder_siemens_vdo_get_upload(
    SubGhzProtocolEncoderSiemensVdo* instance);

/* One Manchester bit: 1 = pulse then gap (falling data edge), 0 = gap then pulse
   (rising data edge) — exactly what the rtl_433 zerobit decoder reads back. */
static size_t siemens_vdo_emit_bit(LevelDuration* upload, size_t index, bool bit) {
    if(index + 2 > SIEMENS_UPLOAD_MAX) return index;
    if(bit) {
        upload[index++] = level_duration_make(true, SIEMENS_TE);
        upload[index++] = level_duration_make(false, SIEMENS_TE);
    } else {
        upload[index++] = level_duration_make(false, SIEMENS_TE);
        upload[index++] = level_duration_make(true, SIEMENS_TE);
    }
    return index;
}

static bool subghz_protocol_encoder_siemens_vdo_get_upload(
    SubGhzProtocolEncoderSiemensVdo* instance) {
    furi_assert(instance);

    /* Reconstruct the 12 payload bytes: b0..b3 from the ID (little-endian),
       b4..b11 from the 64-bit Key (big-endian). */
    uint8_t b[SIEMENS_PAYLOAD_BYTES];
    uint32_t serial = instance->serial_full;
    b[0] = (uint8_t)(serial & 0xFF);
    b[1] = (uint8_t)((serial >> 8) & 0xFF);
    b[2] = (uint8_t)((serial >> 16) & 0xFF);
    b[3] = (uint8_t)((serial >> 24) & 0xFF);
    for(int i = 0; i < 8; i++) {
        b[4 + i] = (uint8_t)(instance->generic.data >> (56 - 8 * i));
    }

    size_t index = 0;
    /* Preamble: a run of 1s to establish the ~220us clock before the sync. */
    for(int i = 0; i < SIEMENS_PREAMBLE_PAIRS; i++) {
        index = siemens_vdo_emit_bit(instance->encoder.upload, index, true);
    }
    /* 16-bit sync word 0x6001, MSB first. */
    for(int k = 15; k >= 0; k--) {
        index = siemens_vdo_emit_bit(instance->encoder.upload, index, (SIEMENS_SYNC >> k) & 1U);
    }
    /* 96 payload bits: byte b0 first, MSB first — matching the decoder. */
    for(int i = 0; i < SIEMENS_PAYLOAD_BYTES; i++) {
        for(int k = 7; k >= 0; k--) {
            index = siemens_vdo_emit_bit(instance->encoder.upload, index, (b[i] >> k) & 1U);
        }
    }
    if(index + 1 > SIEMENS_UPLOAD_MAX) {
        FURI_LOG_E(TAG, "Upload size %d exceeds buffer %d", (int)index, SIEMENS_UPLOAD_MAX);
        return false;
    }
    /* Inter-frame gap (> reset_limit) so each repeat starts a fresh row. */
    instance->encoder.upload[index++] = level_duration_make(false, 80000);

    instance->encoder.size_upload = index;
    return true;
}

/* vendored from lib/subghz/protocols/common.c (not exported) */
void subghz_protocol_encoder_common_free(void* context) {
    furi_assert(context);
    SubGhzProtocolEncoderCommon* instance = context;
    free(instance->encoder.upload);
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

void* subghz_protocol_encoder_siemens_vdo_alloc(SubGhzEnvironment* environment) {
    UNUSED(environment);
    SubGhzProtocolEncoderSiemensVdo* instance = malloc(sizeof(SubGhzProtocolEncoderSiemensVdo));
    furi_check(instance);

    instance->base.protocol = &subghz_protocol_siemens_vdo;
    instance->generic.protocol_name = instance->base.protocol->name;
    instance->serial_full = 0;

    instance->encoder.repeat = SIEMENS_TX_REPEATS;
    instance->encoder.size_upload = SIEMENS_UPLOAD_MAX;
    instance->encoder.upload = malloc(instance->encoder.size_upload * sizeof(LevelDuration));
    instance->encoder.is_running = false;
    return instance;
}

SubGhzProtocolStatus subghz_protocol_encoder_siemens_vdo_deserialize(
    void* context,
    FlipperFormat* flipper_format) {
    { /* Valkyrie mismatch protection: reject a .sub whose Protocol != this encoder */
        FuriString* _ff_proto = furi_string_alloc();
        flipper_format_rewind(flipper_format);
        bool _ff_match =
            flipper_format_read_string(flipper_format, "Protocol", _ff_proto) &&
            furi_string_equal(_ff_proto, ((SubGhzProtocolEncoderBase*)context)->protocol->name);
        furi_string_free(_ff_proto);
        if(!_ff_match) return SubGhzProtocolStatusError;
    }

    furi_assert(context);
    SubGhzProtocolEncoderSiemensVdo* instance = context;
    SubGhzProtocolStatus res = SubGhzProtocolStatusError;
    do {
        res = subghz_block_generic_deserialize_check_count_bit(
            &instance->generic,
            flipper_format,
            subghz_protocol_siemens_vdo_enc_const.min_count_bit_for_found);
        if(res != SubGhzProtocolStatusOk) {
            FURI_LOG_E(TAG, "Deserialize error");
            break;
        }
        /* b0..b3 come from the "Serial" field (generic deserialize does not load it). */
        uint32_t serial = 0;
        flipper_format_rewind(flipper_format);
        flipper_format_read_uint32(flipper_format, "Serial", &serial, 1);
        instance->serial_full = serial;

        flipper_format_read_uint32(
            flipper_format, "Repeat", (uint32_t*)&instance->encoder.repeat, 1);

        if(!subghz_protocol_encoder_siemens_vdo_get_upload(instance)) {
            res = SubGhzProtocolStatusErrorEncoderGetUpload;
            break;
        }
        instance->encoder.is_running = true;
    } while(false);

    return res;
}

static const SubGhzProtocolEncoder enc_siemens_vdo_vt = {
    .alloc = subghz_protocol_encoder_siemens_vdo_alloc,
    .free = subghz_protocol_encoder_common_free,
    .deserialize = subghz_protocol_encoder_siemens_vdo_deserialize,
    .stop = subghz_protocol_encoder_common_stop,
    .yield = subghz_protocol_encoder_common_yield,
};

/* Plugin-local protocol object: encoder alloc points base.protocol here. */
const SubGhzProtocol subghz_protocol_siemens_vdo = {
    .name = SIEMENS_VDO_PROTOCOL_NAME,
    .type = SubGhzProtocolTypeDynamic,
    .flag = SubGhzProtocolFlag_315 | SubGhzProtocolFlag_433 | SubGhzProtocolFlag_AM |
            SubGhzProtocolFlag_Decodable | SubGhzProtocolFlag_Load | SubGhzProtocolFlag_Save |
            SubGhzProtocolFlag_Send,
    .decoder = NULL,
    .encoder = &enc_siemens_vdo_vt,
};

static const SubGhzEncodePluginEntry enc_siemens_vdo_entry = {
    .name = SIEMENS_VDO_PROTOCOL_NAME,
    .encoder = &enc_siemens_vdo_vt};
static const FlipperAppPluginDescriptor enc_siemens_vdo_descriptor = {
    .appid = SUBGHZ_ENCODE_PLUGIN_APP_ID,
    .ep_api_version = SUBGHZ_ENCODE_PLUGIN_API_VERSION,
    .entry_point = &enc_siemens_vdo_entry};
const FlipperAppPluginDescriptor* enc_siemens_vdo_ep(void) {
    return &enc_siemens_vdo_descriptor;
}
