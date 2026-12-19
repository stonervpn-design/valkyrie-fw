/* enc_opel_mokka.fal : SD encoder for opel_mokka — exact-frame REPLAY.
 *
 * Opel Mokka (and other HITAG-AES / PSA-frame fobs) carry a 64-bit encrypted
 * rolling payload whose cipher is not reversed (rtl_433 and KAT treat it as
 * opaque, and no known PSA key decrypts a real Mokka fob). We therefore cannot
 * forge a valid next-counter frame, so this encoder faithfully RE-TRANSMITS the
 * captured frame as clean FSK Manchester-zerobit at 100us half-bit — the 268-bit
 * message rtl_433 reads: 88 preamble zeros, the 82-bit packet, 15 zeros, the
 * packet again (the slicer prepends its own hard-coded leading 0).
 */
/* plugin-unique globals (fbt also links plugin sources into firmware.elf) */
#define subghz_protocol_encoder_common_free enc_opel_mokka__subghz_protocol_encoder_common_free
#define subghz_protocol_encoder_common_stop enc_opel_mokka__subghz_protocol_encoder_common_stop
#define subghz_protocol_encoder_common_yield enc_opel_mokka__subghz_protocol_encoder_common_yield
#define subghz_protocol_encoder_opel_mokka_alloc \
    enc_opel_mokka__subghz_protocol_encoder_opel_mokka_alloc
#define subghz_protocol_encoder_opel_mokka_deserialize \
    enc_opel_mokka__subghz_protocol_encoder_opel_mokka_deserialize
#define subghz_protocol_opel_mokka enc_opel_mokka__subghz_protocol_opel_mokka
#include <lib/subghz/encode_plugin.h>
#include <flipper_application/flipper_application.h>
#include <string.h>
#include <lib/subghz/protocols/opel_mokka.h>
#include <lib/subghz/protocols/pp_auto_common.h>
#include <lib/subghz/blocks/const.h>
#include <lib/subghz/blocks/decoder.h>
#include <lib/subghz/blocks/encoder.h>
#include <lib/subghz/blocks/generic.h>
#include <lib/subghz/protocols/common.h>
#include <furi_hal_subghz.h>

#define TAG "SubGhzProtocolOpelMokka"
#define OPEL_MOKKA_TE 100
#define OPEL_MOKKA_TX_REPEATS 4
#define OPEL_MOKKA_PREAMBLE_ZEROS 88
#define OPEL_MOKKA_GAP_ZEROS 15
/* 267 transmitted symbols x 2 LevelDuration + 1 gap = 535 */
#define OPEL_MOKKA_UPLOAD_MAX 560

struct SubGhzProtocolEncoderOpelMokka {
    SubGhzProtocolEncoderBase base;

    SubGhzProtocolBlockEncoder encoder;
    SubGhzBlockGeneric generic;
    uint32_t extra; /* 18-bit frame tail, from the "Cnt" field */
};

static const SubGhzBlockConst subghz_protocol_opel_mokka_enc_const = {
    .te_short = OPEL_MOKKA_TE,
    .te_long = 2 * OPEL_MOKKA_TE,
    .te_delta = 50,
    .min_count_bit_for_found = 82,
};

static bool
    subghz_protocol_encoder_opel_mokka_get_upload(SubGhzProtocolEncoderOpelMokka* instance);

/* One Manchester-zerobit bit — the exact pair the zerobit decoder reads back in
   this position-based (no sync-word) frame, verified byte-exact by round-trip:
   1 = gap then pulse, 0 = pulse then gap. (Opposite polarity to the sync-hunting
   siemens_vdo encoder, whose inverted-sync path hid the convention.) */
static size_t opel_mokka_emit_bit(LevelDuration* upload, size_t index, bool bit) {
    if(index + 2 > OPEL_MOKKA_UPLOAD_MAX) return index;
    if(bit) {
        upload[index++] = level_duration_make(false, OPEL_MOKKA_TE);
        upload[index++] = level_duration_make(true, OPEL_MOKKA_TE);
    } else {
        upload[index++] = level_duration_make(true, OPEL_MOKKA_TE);
        upload[index++] = level_duration_make(false, OPEL_MOKKA_TE);
    }
    return index;
}

/* Emit the 82-bit packet: 64 data bits (MSB first) then 18 extra bits. */
static size_t opel_mokka_emit_packet(
    LevelDuration* upload,
    size_t index,
    uint64_t data,
    uint32_t extra) {
    for(int k = 63; k >= 0; k--) {
        index = opel_mokka_emit_bit(upload, index, (data >> k) & 1U);
    }
    for(int k = 17; k >= 0; k--) {
        index = opel_mokka_emit_bit(upload, index, (extra >> k) & 1U);
    }
    return index;
}

static bool
    subghz_protocol_encoder_opel_mokka_get_upload(SubGhzProtocolEncoderOpelMokka* instance) {
    furi_assert(instance);

    uint64_t data = instance->generic.data;
    uint32_t extra = instance->extra & 0x3FFFF;

    size_t index = 0;
    /* 88 preamble zeros (the decoder prepends its own hard-coded leading 0). */
    for(int i = 0; i < OPEL_MOKKA_PREAMBLE_ZEROS; i++) {
        index = opel_mokka_emit_bit(instance->encoder.upload, index, false);
    }
    /* The 82-bit packet. */
    index = opel_mokka_emit_packet(instance->encoder.upload, index, data, extra);
    /* 15 zeros between the two packets. */
    for(int i = 0; i < OPEL_MOKKA_GAP_ZEROS; i++) {
        index = opel_mokka_emit_bit(instance->encoder.upload, index, false);
    }
    /* The packet again. */
    index = opel_mokka_emit_packet(instance->encoder.upload, index, data, extra);

    if(index + 1 > OPEL_MOKKA_UPLOAD_MAX) {
        FURI_LOG_E(TAG, "Upload size %d exceeds buffer %d", (int)index, OPEL_MOKKA_UPLOAD_MAX);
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

void* subghz_protocol_encoder_opel_mokka_alloc(SubGhzEnvironment* environment) {
    UNUSED(environment);
    SubGhzProtocolEncoderOpelMokka* instance = malloc(sizeof(SubGhzProtocolEncoderOpelMokka));
    furi_check(instance);

    instance->base.protocol = &subghz_protocol_opel_mokka;
    instance->generic.protocol_name = instance->base.protocol->name;
    instance->extra = 0;

    instance->encoder.repeat = OPEL_MOKKA_TX_REPEATS;
    instance->encoder.size_upload = OPEL_MOKKA_UPLOAD_MAX;
    instance->encoder.upload = malloc(instance->encoder.size_upload * sizeof(LevelDuration));
    instance->encoder.is_running = false;
    return instance;
}

SubGhzProtocolStatus subghz_protocol_encoder_opel_mokka_deserialize(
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
    SubGhzProtocolEncoderOpelMokka* instance = context;
    SubGhzProtocolStatus res = SubGhzProtocolStatusError;
    do {
        res = subghz_block_generic_deserialize_check_count_bit(
            &instance->generic,
            flipper_format,
            subghz_protocol_opel_mokka_enc_const.min_count_bit_for_found);
        if(res != SubGhzProtocolStatusOk) {
            FURI_LOG_E(TAG, "Deserialize error");
            break;
        }
        /* The 18-bit frame tail comes from the "Cnt" field. */
        uint32_t cnt = 0;
        flipper_format_rewind(flipper_format);
        flipper_format_read_uint32(flipper_format, "Cnt", &cnt, 1);
        instance->extra = cnt & 0x3FFFF;

        flipper_format_read_uint32(
            flipper_format, "Repeat", (uint32_t*)&instance->encoder.repeat, 1);

        if(!subghz_protocol_encoder_opel_mokka_get_upload(instance)) {
            res = SubGhzProtocolStatusErrorEncoderGetUpload;
            break;
        }
        instance->encoder.is_running = true;
    } while(false);

    return res;
}

static const SubGhzProtocolEncoder enc_opel_mokka_vt = {
    .alloc = subghz_protocol_encoder_opel_mokka_alloc,
    .free = subghz_protocol_encoder_common_free,
    .deserialize = subghz_protocol_encoder_opel_mokka_deserialize,
    .stop = subghz_protocol_encoder_common_stop,
    .yield = subghz_protocol_encoder_common_yield,
};

/* Plugin-local protocol object: encoder alloc points base.protocol here. */
const SubGhzProtocol subghz_protocol_opel_mokka = {
    .name = OPEL_MOKKA_PROTOCOL_NAME,
    .type = SubGhzProtocolTypeDynamic,
    .flag = SubGhzProtocolFlag_433 | SubGhzProtocolFlag_FM | SubGhzProtocolFlag_Decodable |
            SubGhzProtocolFlag_Load | SubGhzProtocolFlag_Save | SubGhzProtocolFlag_Send,
    .decoder = NULL,
    .encoder = &enc_opel_mokka_vt,
};

static const SubGhzEncodePluginEntry enc_opel_mokka_entry = {
    .name = OPEL_MOKKA_PROTOCOL_NAME,
    .encoder = &enc_opel_mokka_vt};
static const FlipperAppPluginDescriptor enc_opel_mokka_descriptor = {
    .appid = SUBGHZ_ENCODE_PLUGIN_APP_ID,
    .ep_api_version = SUBGHZ_ENCODE_PLUGIN_API_VERSION,
    .entry_point = &enc_opel_mokka_entry};
const FlipperAppPluginDescriptor* enc_opel_mokka_ep(void) {
    return &enc_opel_mokka_descriptor;
}
