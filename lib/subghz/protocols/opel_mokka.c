#include "opel_mokka.h"
#include "pp_auto_common.h"
#include "common.h"
#include "../encode_plugin.h"

/*
 * Opel Mokka car key decoder (receive only).
 *
 * Ported from the rtl_433 device driver
 *   src/devices/opel_mokka.c  (opel_mokka_decode, r_device "Opel Mokka Car Key")
 * and KAT's src/protocols/opel_mokka.rs.
 *
 * RF profile:
 *   - Carrier: 433.92 MHz, 2-FSK (FM). rtl_433 presumes a HITAG AES (NCF29A1M)
 *     transponder key; other brands using it may decode too.
 *   - Modulation: FSK_PULSE_MANCHESTER_ZEROBIT, half-bit ~100us (full bit ~200us),
 *     rtl_433 reset_limit 1000us, tolerance 0.
 *
 * Frame layout — the message is exactly 268 bits (the slicer's hard-coded leading
 * 0, then the packet twice with 15 zeros between):
 *
 *   row bits 0..=88   : zeros (bytes 0..10 checked == first 88 bits)
 *   row bit  89       : start bit (1)
 *   row bits 90..=100 : key ID (11 bits)
 *   row bits 101..=105: event type (5 bits): 26 (0x1A) for lock & unlock,
 *                       3 for the periodic zero-filled packet (proximity)
 *   row bits 106..=169: encrypted payload (64 bits)
 *   row bit  170      : end bit (1)
 *   row bits 171..=185: 15 zeros
 *   row bits 186..=267: the packet again (its key ID at 187..=197)
 *
 * Gating (the C's checks): exactly 268 bits; first 11 bytes zero; both key IDs
 * equal; key ID != 0. There is no checksum (rtl_433 prints no mic). The repeated
 * key ID is the only integrity check, which makes the structural gate strong.
 *
 * Field mapping: serial = key ID, button = event type, no counter.
 * data = the first packet's leading 64 bits (start bit..payload bit 62, bits
 * 89..=152); extra (18 bits, stored in generic.cnt) = bits 153..=170 (the rest of
 * the payload and the end bit). data_count_bit = 82, matching KAT.
 *
 * The 80 bits between the start and end bits are a PSA frame (KAT, 2026-12-09):
 * the key ID and event are PSA's unenciphered 16-bit header; the encrypted
 * payload its 64 other bits. No PSA key in the known range decrypts a real Mokka
 * fob, so this stays its own protocol.
 *
 * Encoder: encrypted rolling payload (unreversed cipher) -> exact-frame REPLAY
 * only (enc_opel_mokka.fal); a next-counter frame cannot be forged.
 */

#define TAG "OpelMokka"

#define OPEL_MOKKA_ROW_BITS   268U
#define OPEL_MOKKA_FRAME_BITS 82U
#define OPEL_MOKKA_FRAME_START 89U
// rtl_433 FSK_PULSE_MANCHESTER_ZEROBIT reset_limit (us): a gap longer than this
// ends the row/message.
#define OPEL_MOKKA_RESET 1000U
// Row buffer: 268 bits -> 34 bytes (272 bits). Reject any row that overflows.
#define OPEL_MOKKA_ROW_BYTES 34U
#define OPEL_MOKKA_ROW_MAX   512U // overlength cap (reject rows longer than this)

static const SubGhzBlockConst subghz_protocol_opel_mokka_const = {
    .te_short = 100,
    .te_long = 200,
    .te_delta = 50,
    .min_count_bit_for_found = OPEL_MOKKA_FRAME_BITS,
};

struct SubGhzProtocolDecoderOpelMokka {
    SubGhzProtocolDecoderBase base;

    SubGhzBlockDecoder decoder;
    SubGhzBlockGeneric generic;

    // rtl_433 FSK_PULSE_MANCHESTER_ZEROBIT slicer state (tolerance=0), identical to
    // the Siemens VDO port: tolerates noisy pulses, recovers bits from the time
    // since the last data edge, breaks a row only on a gap over the reset limit.
    int32_t time_since_last; // us accumulated since the last recovered data edge
    bool lead_zero_pending; // emit the slicer's hard-coded leading 0 at row start
    uint16_t row_bits; // bits recovered in the current row (saturates at ROW_MAX)
    uint8_t row[OPEL_MOKKA_ROW_BYTES]; // row bits packed MSB-first
    bool crc_check; // structural validity (true once a 268-bit frame parsed)
};

struct SubGhzProtocolEncoderOpelMokka {
    SubGhzProtocolEncoderBase base;

    SubGhzProtocolBlockEncoder encoder;
    SubGhzBlockGeneric generic;
};

const SubGhzProtocolDecoder subghz_protocol_opel_mokka_decoder = {
    .alloc = subghz_protocol_decoder_opel_mokka_alloc,
    .free = subghz_protocol_decoder_common_free,

    .feed = subghz_protocol_decoder_opel_mokka_feed,
    .reset = subghz_protocol_decoder_opel_mokka_reset,

    .get_hash_data = subghz_protocol_decoder_opel_mokka_get_hash_data,
    .serialize = subghz_protocol_decoder_opel_mokka_serialize,
    .deserialize = subghz_protocol_decoder_opel_mokka_deserialize,
    .get_string = subghz_protocol_decoder_common_get_string,
};

// Exact-frame REPLAY encoder (enc_opel_mokka.fal). The 64-bit payload uses an
// unreversed cipher, so a next-counter frame cannot be forged; the encoder
// re-transmits the captured frame verbatim.
static const SubGhzEncoderExternal subghz_protocol_opel_mokka_encoder_ext =
    SUBGHZ_ENCODER_EXTERNAL("enc_opel_mokka");

const SubGhzProtocol subghz_protocol_opel_mokka = {
    .name = OPEL_MOKKA_PROTOCOL_NAME,
    .type = SubGhzProtocolTypeDynamic,
    .flag = SubGhzProtocolFlag_433 | SubGhzProtocolFlag_FM | SubGhzProtocolFlag_Decodable |
            SubGhzProtocolFlag_Load | SubGhzProtocolFlag_Save | SubGhzProtocolFlag_Send,

    .decoder = &subghz_protocol_opel_mokka_decoder,
    .encoder = &subghz_protocol_opel_mokka_encoder_ext.vtable,
};

// ============================================================================
// Bit extraction: `len` (<=64) bits from the packed row buffer, MSB-first.
// ============================================================================

static uint64_t opel_mokka_get_bits(const uint8_t* row, uint16_t start, uint8_t len) {
    uint64_t v = 0;
    for(uint8_t i = 0; i < len; i++) {
        uint16_t pos = (uint16_t)(start + i);
        uint8_t bit = (uint8_t)((row[pos >> 3] >> (7 - (pos & 7))) & 1U);
        v = (v << 1) | (uint64_t)bit;
    }
    return v;
}

// ============================================================================
// Field recovery from generic (works for both live decode and file reload):
// generic.serial = key ID, generic.btn = event, generic.cnt = 18-bit extra.
// ============================================================================

static void opel_mokka_check_remote_controller(SubGhzProtocolDecoderOpelMokka* instance) {
    // Fields already live in generic (serial/btn/cnt); nothing derived from data.
    UNUSED(instance);
}

// ============================================================================
// Frame validation + field extraction (opel_mokka_decode on one 268-bit row).
// ============================================================================

static void opel_mokka_process_row(SubGhzProtocolDecoderOpelMokka* instance) {
    if(instance->row_bits != OPEL_MOKKA_ROW_BITS) return;

    // First 11 bytes (bits 0..87) must be zero.
    for(uint8_t i = 0; i < 11; i++) {
        if(instance->row[i] != 0) return;
    }

    uint16_t key_id = (uint16_t)opel_mokka_get_bits(instance->row, 90, 11);
    // KAT id_at(90 + 12*8 + 1): the second packet's key ID, based on the first
    // key-id position (90), not the frame start — i.e. bit 187.
    uint16_t key_id2 = (uint16_t)opel_mokka_get_bits(instance->row, 90 + 12 * 8 + 1, 11);
    if(key_id == 0 || key_id != key_id2) return;

    uint8_t event = (uint8_t)opel_mokka_get_bits(instance->row, 101, 5);
    uint64_t data = opel_mokka_get_bits(instance->row, OPEL_MOKKA_FRAME_START, 64);
    uint32_t extra = (uint32_t)opel_mokka_get_bits(instance->row, OPEL_MOKKA_FRAME_START + 64, 18);

    instance->generic.serial = key_id;
    instance->generic.data = data;
    instance->generic.data_count_bit = OPEL_MOKKA_FRAME_BITS;
    instance->generic.btn = event;
    instance->generic.cnt = extra;
    instance->crc_check = true;

    // Feed the hash helper (ppa_decoder_hash_blocks reads decoder.decode_*).
    instance->decoder.decode_data = data;
    instance->decoder.decode_count_bit = OPEL_MOKKA_FRAME_BITS;

    FURI_LOG_D(TAG, "Frame ok: Id:%03X Evt:%02X", key_id, event);

    if(instance->base.callback) {
        instance->base.callback(&instance->base, instance->base.context);
    }
}

// ============================================================================
// Decoder: alloc / reset / bit push
// ============================================================================

void* subghz_protocol_decoder_opel_mokka_alloc(SubGhzEnvironment* environment) {
    UNUSED(environment);
    SubGhzProtocolDecoderOpelMokka* instance = calloc(1, sizeof(SubGhzProtocolDecoderOpelMokka));
    instance->base.protocol = &subghz_protocol_opel_mokka;
    instance->generic.protocol_name = instance->base.protocol->name;
    return instance;
}

void subghz_protocol_decoder_opel_mokka_reset(void* context) {
    furi_check(context);
    SubGhzProtocolDecoderOpelMokka* instance = context;
    instance->decoder.parser_step = 0;
    instance->time_since_last = 0;
    instance->row_bits = 0;
    instance->lead_zero_pending = true;
    for(uint8_t i = 0; i < OPEL_MOKKA_ROW_BYTES; i++) instance->row[i] = 0;
}

// One recovered Manchester-zerobit data bit is packed MSB-first into the row
// buffer; the row is validated at the terminating gap (not per bit).
static void opel_mokka_push_bit(SubGhzProtocolDecoderOpelMokka* instance, bool data) {
    uint16_t idx = instance->row_bits;
    if(idx < OPEL_MOKKA_ROW_BYTES * 8U) {
        if(data) instance->row[idx >> 3] |= (uint8_t)(1U << (7 - (idx & 7)));
    }
    if(instance->row_bits < OPEL_MOKKA_ROW_MAX) instance->row_bits++;
}

// ============================================================================
// Decoder: feed — direct port of rtl_433's pulse_slicer_manchester_zerobit with
// tolerance=0 (same as siemens_vdo), reset_limit 1000us, short 100us.
// ============================================================================

void subghz_protocol_decoder_opel_mokka_feed(void* context, bool level, uint32_t duration) {
    furi_check(context);
    SubGhzProtocolDecoderOpelMokka* instance = context;

    const int32_t s_short = (int32_t)subghz_protocol_opel_mokka_const.te_short; // 100us
    const int32_t three_s = 3 * s_short; // integer form of 1.5 x short_width
    const int32_t dur = (int32_t)duration;

    // Gap over the reset limit: end the row, validate it, then arm the next row.
    if(!level && duration > OPEL_MOKKA_RESET) {
        opel_mokka_process_row(instance);
        instance->time_since_last = 0;
        instance->row_bits = 0;
        instance->lead_zero_pending = true;
        for(uint8_t i = 0; i < OPEL_MOKKA_ROW_BYTES; i++) instance->row[i] = 0;
        return;
    }

    // Row start: emit the slicer's hard-coded leading 0 before the first edge.
    if(instance->lead_zero_pending) {
        instance->lead_zero_pending = false;
        opel_mokka_push_bit(instance, false);
    }

    if(2 * (dur + instance->time_since_last) > three_s) {
        // Data edge: pulse end (level true) -> 1, gap end (level false) -> 0.
        instance->time_since_last = 0;
        opel_mokka_push_bit(instance, level);
    } else {
        instance->time_since_last += dur;
    }
}

// ============================================================================
// Decoder: hash / serialize / deserialize
// ============================================================================

uint8_t subghz_protocol_decoder_opel_mokka_get_hash_data(void* context) {
    furi_check(context);
    SubGhzProtocolDecoderOpelMokka* instance = context;
    return subghz_protocol_blocks_get_hash_data(&instance->decoder, sizeof(uint64_t));
}

SubGhzProtocolStatus subghz_protocol_decoder_opel_mokka_serialize(
    void* context,
    FlipperFormat* flipper_format,
    SubGhzRadioPreset* preset) {
    furi_check(context);
    SubGhzProtocolDecoderOpelMokka* instance = context;

    opel_mokka_check_remote_controller(instance);

    SubGhzProtocolStatus ret =
        subghz_block_generic_serialize(&instance->generic, flipper_format, preset);
    if(ret != SubGhzProtocolStatusOk) return ret;

    return ppa_serialize_fields(
        flipper_format,
        PP_FIELD_SERIAL | PP_FIELD_BTN | PP_FIELD_CNT,
        instance->generic.serial,
        instance->generic.btn,
        instance->generic.cnt,
        0);
}

SubGhzProtocolStatus
    subghz_protocol_decoder_opel_mokka_deserialize(void* context, FlipperFormat* flipper_format) {
    furi_check(context);
    SubGhzProtocolDecoderOpelMokka* instance = context;
    flipper_format_rewind(flipper_format);
    return subghz_block_generic_deserialize_check_count_bit(
        &instance->generic,
        flipper_format,
        subghz_protocol_opel_mokka_const.min_count_bit_for_found);
}
