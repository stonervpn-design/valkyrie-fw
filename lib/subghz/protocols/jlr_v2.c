/*
 * JLR V2: 2023 Land Rover (Defender L663) RKE key fob. Decode and transmit.
 *
 * 2-FSK, Manchester (~63.4 us half-bit), CRC-16/CCITT (XMODEM). The 18-byte frame carries a
 * cleartext 16-bit counter (presses << 1) masked with the fob's own ID, which is present in the
 * same frame -- there is NO cipher and NO secret. A press sends the frame twice (flags 40 then 48),
 * each behind a wake-up preamble; held repeats and the release frame follow with a short preamble.
 * The next valid code is counter + 1, re-masked with the ID and re-CRC'd.
 *
 * Native C port for Valkyrie firmware of KAT's own JLR V2 decoder (KAT added the encoder too).
 * Source: KaraZajac/KAT, src/protocols/jlr_v2.rs + src/protocols/burst.rs (BSD-3-Clause). Frame
 * layout, header, CRC-16/XMODEM, the ID mask, the whole-burst Manchester reader (both polarities,
 * both phases), framing and the counter advance all translated faithfully from those files.
 * Display name from whatthefxck/doctor-firmware. KAT is BSD-3-Clause; attribution preserved.
 *
 * Structural template: lib/subghz/protocols/mercedes_v1.c and vw_1.c.
 */

#include "jlr_v2.h"

#include "../blocks/decoder.h"
#include "../blocks/encoder.h"
#include "../blocks/generic.h"

#include "../blocks/custom_btn_i.h"

#include <string.h>

// --- air format, from jlr_v2.rs:89-112 ---
#define JLR_V2_HALF_US   63U
#define JLR_V2_TOL_US    30U
#define JLR_V2_FRAME_BYTES 18
#define JLR_V2_FRAME_BITS  (JLR_V2_FRAME_BYTES * 8) // 144 on-air bits
// Stored form: the 8-byte press (bytes 8..15), which is all the encoder needs (type byte is
// header-gated to 0x27 and the CRC/folded-ID are recomputed). generic.data holds these 64 bits.
#define JLR_V2_KEY_BITS  64
// Longest burst kept, in half-bits (jlr_v2.rs:100).
#define JLR_V2_MAX_HALVES 4096

// Encoder waveform (jlr_v2.rs:106-112).
#define JLR_V2_PREAMBLE_PAIRS 370
#define JLR_V2_PREAMBLE_US    (2U * JLR_V2_HALF_US)
#define JLR_V2_SYNC_US        2040U
#define JLR_V2_GAP_US         2000U

#define JLR_V2_UPLOAD_CAPACITY 4096
#define JLR_V2_REPEAT_DEFAULT  1

// Button codes (jlr_v2.rs:30-31): 01 Lock, 02 Unlock, 04 Trunk, 00 Release.
#define JLR_V2_BTN_LOCK   0x01U
#define JLR_V2_BTN_UNLOCK 0x02U
#define JLR_V2_BTN_TRUNK  0x04U

// Sync, length, type: the frame's first 40 bits (jlr_v2.rs:98).
static const uint8_t jlr_v2_header[5] = {0xD3, 0x74, 0x54, 0x0E, 0x27};
#define JLR_V2_HEADER_BITS 40

struct SubGhzProtocolDecoderJlrV2 {
    SubGhzProtocolDecoderBase base;

    SubGhzBlockDecoder decoder;
    SubGhzBlockGeneric generic;

    // burst reader (burst.rs BurstReader, plain path)
    uint8_t halves[JLR_V2_MAX_HALVES];
    uint16_t halves_len;
    bool before_valid;
    bool before;
};

struct SubGhzProtocolEncoderJlrV2 {
    SubGhzProtocolEncoderBase base;

    SubGhzProtocolBlockEncoder encoder;
    SubGhzBlockGeneric generic;
};

const SubGhzProtocolDecoder subghz_protocol_jlr_v2_decoder = {
    .alloc = subghz_protocol_decoder_jlr_v2_alloc,
    .free = subghz_protocol_decoder_jlr_v2_free,
    .feed = subghz_protocol_decoder_jlr_v2_feed,
    .reset = subghz_protocol_decoder_jlr_v2_reset,
    .get_hash_data = subghz_protocol_decoder_jlr_v2_get_hash_data,
    .serialize = subghz_protocol_decoder_jlr_v2_serialize,
    .deserialize = subghz_protocol_decoder_jlr_v2_deserialize,
    .get_string = subghz_protocol_decoder_jlr_v2_get_string,
};

const SubGhzProtocolEncoder subghz_protocol_jlr_v2_encoder = {
    .alloc = subghz_protocol_encoder_jlr_v2_alloc,
    .free = subghz_protocol_encoder_jlr_v2_free,
    .deserialize = subghz_protocol_encoder_jlr_v2_deserialize,
    .stop = subghz_protocol_encoder_jlr_v2_stop,
    .yield = subghz_protocol_encoder_jlr_v2_yield,
};

// rf: FM (2-FSK), Manchester, 315/433.92 (jlr_v2.rs:70-82, 246-248).
const SubGhzProtocol subghz_protocol_jlr_v2 = {
    .name = SUBGHZ_PROTOCOL_JLR_V2_NAME,
    .type = SubGhzProtocolTypeDynamic,
    .flag = SubGhzProtocolFlag_315 | SubGhzProtocolFlag_433 | SubGhzProtocolFlag_FM |
            SubGhzProtocolFlag_Decodable | SubGhzProtocolFlag_Load | SubGhzProtocolFlag_Save |
            SubGhzProtocolFlag_Send,
    .decoder = &subghz_protocol_jlr_v2_decoder,
    .encoder = &subghz_protocol_jlr_v2_encoder,
};

// CRC-16/XMODEM: poly 0x1021, init 0, no reflection, no final XOR (jlr_v2.rs:115-123).
static uint16_t jlr_v2_crc16(const uint8_t* data, size_t len) {
    uint16_t crc = 0;
    for(size_t k = 0; k < len; k++) {
        crc ^= (uint16_t)data[k] << 8;
        for(uint8_t i = 0; i < 8; i++) {
            crc = (crc & 0x8000U) ? (uint16_t)((crc << 1) ^ 0x1021U) : (uint16_t)(crc << 1);
        }
    }
    return crc;
}

static uint32_t jlr_v2_absdiff(uint32_t a, uint32_t b) {
    return (a > b) ? (a - b) : (b - a);
}

// --- field helpers ---
static uint8_t jlr_v2_data_byte(uint64_t data, uint8_t frame_index) {
    // data holds frame bytes 8..15; frame_index is the on-air byte number (8..15).
    const uint8_t k = (uint8_t)(frame_index - 8U);
    return (uint8_t)(data >> (8U * (7U - k)));
}

static void jlr_v2_parse_fields(SubGhzBlockGeneric* instance) {
    const uint64_t data = instance->data;
    const uint8_t id0 = jlr_v2_data_byte(data, 12);
    const uint8_t id2 = jlr_v2_data_byte(data, 14);
    const uint8_t id3 = jlr_v2_data_byte(data, 15);
    const uint8_t b8 = jlr_v2_data_byte(data, 8);
    const uint8_t b10 = jlr_v2_data_byte(data, 10);
    const uint8_t b11 = jlr_v2_data_byte(data, 11);

    instance->serial = (uint32_t)(data & 0xFFFFFFFFUL); // bytes 12..15 = the fob ID
    instance->btn = (uint8_t)(b8 ^ id0);
    instance->cnt = (uint16_t)(((uint16_t)(b10 ^ id2) << 8) | (uint16_t)(b11 ^ id3)) >> 1;
    instance->te = JLR_V2_HALF_US;
    instance->data_count_bit = JLR_V2_KEY_BITS;
}

// Map a pressed D-pad direction to the JLR V2 button code for the on-screen preview.
// Mirrors jlr_v2_select_button: Up=Lock, Down=Unlock, Left=Trunk; else keep captured.
static uint8_t jlr_v2_ui_button(uint8_t custom, uint8_t original_btn) {
    switch(custom) {
    case SUBGHZ_CUSTOM_BTN_UP:
        return JLR_V2_BTN_LOCK;
    case SUBGHZ_CUSTOM_BTN_DOWN:
        return JLR_V2_BTN_UNLOCK;
    case SUBGHZ_CUSTOM_BTN_LEFT:
        return JLR_V2_BTN_TRUNK;
    case SUBGHZ_CUSTOM_BTN_OK:
    default:
        return original_btn;
    }
}

static const char* jlr_v2_btn_name(uint8_t btn) {
    switch(btn) {
    case JLR_V2_BTN_LOCK:
        return "Lock";
    case JLR_V2_BTN_UNLOCK:
        return "Unlock";
    case JLR_V2_BTN_TRUNK:
        return "Trunk";
    case 0:
        return "Release";
    default:
        return "?";
    }
}

// assemble: build an 18-byte frame (jlr_v2.rs:186-201).
static void jlr_v2_assemble(
    uint8_t out[JLR_V2_FRAME_BYTES],
    const uint8_t id[4],
    uint8_t typ,
    uint8_t flags,
    uint8_t aux,
    uint8_t button,
    uint16_t ctr16) {
    out[0] = jlr_v2_header[0];
    out[1] = jlr_v2_header[1];
    out[2] = jlr_v2_header[2];
    out[3] = jlr_v2_header[3];
    out[4] = typ;
    out[5] = flags;
    out[6] = (uint8_t)(id[0] ^ id[2]);
    out[7] = (uint8_t)(id[1] ^ id[3]);
    out[8] = (uint8_t)(button ^ id[0]);
    out[9] = aux;
    out[10] = (uint8_t)((ctr16 >> 8) ^ id[2]);
    out[11] = (uint8_t)((uint8_t)ctr16 ^ id[3]);
    out[12] = id[0];
    out[13] = id[1];
    out[14] = id[2];
    out[15] = id[3];
    const uint16_t crc = jlr_v2_crc16(&out[4], 12);
    out[16] = (uint8_t)(crc >> 8);
    out[17] = (uint8_t)crc;
}

// --- whole-burst Manchester reading over (halves[0..len], then optional closing half) ---
typedef struct {
    const uint8_t* halves;
    size_t len; // including the closing half
} JlrView;

// One Manchester bit at bit-index k of the reading that starts at half `phase`.
// Returns false when the two halves are alike (not a bit) or out of range.
static bool jlr_v2_cell(const JlrView* v, size_t phase, bool inverted, size_t k, bool* value) {
    const size_t p0 = phase + 2U * k;
    const size_t p1 = p0 + 1U;
    if(p1 >= v->len) return false;
    const bool h0 = v->halves[p0] != 0;
    const bool h1 = v->halves[p1] != 0;
    if(h0 == h1) return false;
    *value = h0 ^ inverted;
    return true;
}

static bool jlr_v2_header_at(const JlrView* v, size_t phase, bool inverted, size_t at) {
    for(size_t j = 0; j < JLR_V2_HEADER_BITS; j++) {
        bool val;
        if(!jlr_v2_cell(v, phase, inverted, at + j, &val)) return false;
        const bool want = (jlr_v2_header[j / 8] >> (7U - (j % 8U))) & 1U;
        if(val != want) return false;
    }
    return true;
}

static bool jlr_v2_take_frame(
    const JlrView* v,
    size_t phase,
    bool inverted,
    size_t at,
    uint8_t out[JLR_V2_FRAME_BYTES]) {
    memset(out, 0, JLR_V2_FRAME_BYTES);
    for(size_t i = 0; i < JLR_V2_FRAME_BITS; i++) {
        bool val;
        if(!jlr_v2_cell(v, phase, inverted, at + i, &val)) return false;
        out[i / 8] = (uint8_t)((out[i / 8] << 1) | (val ? 1U : 0U));
    }
    return true;
}

// The first CRC-valid frame in the burst, both phases, both polarities, header anywhere.
static bool jlr_v2_frame_in(const JlrView* v, uint8_t out[JLR_V2_FRAME_BYTES]) {
    if(v->len < 2U * JLR_V2_FRAME_BITS) return false;
    for(size_t phase = 0; phase < 2; phase++) {
        if(v->len <= phase) continue;
        const size_t nbits = (v->len - phase) / 2U;
        for(int inv = 0; inv < 2; inv++) {
            const bool inverted = inv != 0;
            for(size_t at = 0; at < nbits; at++) {
                if(!jlr_v2_header_at(v, phase, inverted, at)) continue;
                if(!jlr_v2_take_frame(v, phase, inverted, at, out)) continue;
                if(jlr_v2_crc16(&out[4], 12) == (uint16_t)(((uint16_t)out[16] << 8) | out[17])) {
                    return true;
                }
            }
        }
    }
    return false;
}

// --- decoder ---
static void jlr_v2_reset_soft(SubGhzProtocolDecoderJlrV2* instance) {
    instance->halves_len = 0;
    instance->before_valid = false;
    instance->before = false;
    instance->decoder.decode_data = 0;
    instance->decoder.decode_count_bit = 0;
}

void* subghz_protocol_decoder_jlr_v2_alloc(SubGhzEnvironment* environment) {
    UNUSED(environment);
    SubGhzProtocolDecoderJlrV2* instance = malloc(sizeof(SubGhzProtocolDecoderJlrV2));
    memset(instance, 0, sizeof(SubGhzProtocolDecoderJlrV2));
    instance->base.protocol = &subghz_protocol_jlr_v2;
    instance->generic.protocol_name = instance->base.protocol->name;
    jlr_v2_reset_soft(instance);
    return instance;
}

void subghz_protocol_decoder_jlr_v2_free(void* context) {
    furi_check(context);
    free(context);
}

void subghz_protocol_decoder_jlr_v2_reset(void* context) {
    furi_check(context);
    jlr_v2_reset_soft(context);
}

static void jlr_v2_store_and_emit(
    SubGhzProtocolDecoderJlrV2* instance,
    const uint8_t b[JLR_V2_FRAME_BYTES]) {
    const uint8_t id[4] = {b[12], b[13], b[14], b[15]};
    uint64_t data = 0;
    for(uint8_t k = 8; k < 16; k++) {
        data = (data << 8) | (uint64_t)b[k];
    }
    uint64_t extra = 0; // bytes 4..7 then CRC 16..17 (48 bits)
    extra = ((uint64_t)b[4] << 40) | ((uint64_t)b[5] << 32) | ((uint64_t)b[6] << 24) |
            ((uint64_t)b[7] << 16) | ((uint64_t)b[16] << 8) | (uint64_t)b[17];

    instance->generic.data = data;
    instance->generic.data_3 = extra;
    instance->generic.data_count_bit = JLR_V2_KEY_BITS;
    jlr_v2_parse_fields(&instance->generic);
    instance->generic.serial = (uint32_t)(((uint32_t)id[0] << 24) | ((uint32_t)id[1] << 16) |
                                           ((uint32_t)id[2] << 8) | id[3]);

    if(!subghz_custom_btn_has_original()) {
        subghz_custom_btn_set_original(instance->generic.btn);
    }
    subghz_custom_btn_set_max(3);

    if(instance->base.callback) {
        instance->base.callback(&instance->base, instance->base.context);
    }
}

// The burst ended: look for a frame in it (plus the optional closing half), then clear it.
static void jlr_v2_burst_end(
    SubGhzProtocolDecoderJlrV2* instance,
    bool closing_valid,
    bool closing_level) {
    if(instance->halves_len == 0) return;
    if(closing_valid && instance->halves_len < JLR_V2_MAX_HALVES) {
        instance->halves[instance->halves_len++] = closing_level ? 1U : 0U;
    }
    JlrView v = {instance->halves, instance->halves_len};
    uint8_t b[JLR_V2_FRAME_BYTES];
    const bool found = jlr_v2_frame_in(&v, b);
    instance->halves_len = 0;
    if(found) {
        jlr_v2_store_and_emit(instance, b);
    }
}

void subghz_protocol_decoder_jlr_v2_feed(void* context, bool level, uint32_t duration) {
    furi_check(context);
    SubGhzProtocolDecoderJlrV2* instance = context;

    uint8_t units = 0;
    if(jlr_v2_absdiff(duration, JLR_V2_HALF_US) <= JLR_V2_TOL_US) {
        units = 1;
    } else if(jlr_v2_absdiff(duration, 2U * JLR_V2_HALF_US) <= JLR_V2_TOL_US) {
        units = 2;
    }

    if(units == 0) {
        jlr_v2_burst_end(instance, true, level);
        instance->before_valid = true;
        instance->before = level;
        return;
    }

    if(instance->halves_len == 0) {
        const bool lead = instance->before_valid ? instance->before : !level;
        instance->halves[instance->halves_len++] = lead ? 1U : 0U;
    }

    if((size_t)instance->halves_len + units > JLR_V2_MAX_HALVES) {
        const uint16_t keep = JLR_V2_MAX_HALVES / 2U;
        const uint16_t drop = (uint16_t)(instance->halves_len - keep);
        memmove(instance->halves, instance->halves + drop, keep);
        instance->halves_len = keep;
    }
    for(uint8_t u = 0; u < units; u++) {
        instance->halves[instance->halves_len++] = level ? 1U : 0U;
    }
}

uint8_t subghz_protocol_decoder_jlr_v2_get_hash_data(void* context) {
    furi_check(context);
    SubGhzProtocolDecoderJlrV2* instance = context;
    uint64_t mix = instance->generic.data;
    return (uint8_t)(mix ^ (mix >> 8) ^ (mix >> 16) ^ (mix >> 24) ^ (mix >> 32) ^ (mix >> 40) ^
                     (mix >> 48) ^ (mix >> 56));
}

SubGhzProtocolStatus subghz_protocol_decoder_jlr_v2_serialize(
    void* context,
    FlipperFormat* flipper_format,
    SubGhzRadioPreset* preset) {
    furi_check(context);
    SubGhzProtocolDecoderJlrV2* instance = context;
    return subghz_block_generic_serialize(&instance->generic, flipper_format, preset);
}

SubGhzProtocolStatus
    subghz_protocol_decoder_jlr_v2_deserialize(void* context, FlipperFormat* flipper_format) {
    furi_check(context);
    SubGhzProtocolDecoderJlrV2* instance = context;
    SubGhzProtocolStatus ret = subghz_block_generic_deserialize(&instance->generic, flipper_format);
    if(ret == SubGhzProtocolStatusOk) {
        if(instance->generic.data_count_bit == JLR_V2_KEY_BITS) {
            jlr_v2_parse_fields(&instance->generic);
        } else {
            ret = SubGhzProtocolStatusErrorValueBitCount;
        }
    }
    return ret;
}

void subghz_protocol_decoder_jlr_v2_get_string(void* context, FuriString* output) {
    furi_check(context);
    SubGhzProtocolDecoderJlrV2* instance = context;
    jlr_v2_parse_fields(&instance->generic);

    subghz_block_generic_global.btn_is_available = true;
    subghz_block_generic_global.cnt_is_available = true;
    subghz_block_generic_global.btn_length_bit = 8;
    subghz_block_generic_global.cnt_length_bit = 16;
    subghz_block_generic_global.current_btn = instance->generic.btn;
    subghz_block_generic_global.current_cnt = instance->generic.cnt;
    if(!subghz_custom_btn_has_original()) {
        subghz_custom_btn_set_original(instance->generic.btn);
    }
    subghz_custom_btn_set_max(3);

    // Preview the pressed D-pad button so the Btn line tracks Up=Lock/Down=Unlock/Left=Trunk.
    uint8_t display_btn = instance->generic.btn;
    uint8_t custom_btn_id = subghz_custom_btn_get();
    if(custom_btn_id != SUBGHZ_CUSTOM_BTN_OK) {
        display_btn = jlr_v2_ui_button(custom_btn_id, instance->generic.btn);
    }

    furi_string_cat_printf(
        output,
        "%s %dbit\r\n"
        "Sn:%08lX\r\n"
        "Btn:%s Cnt:%lu",
        instance->generic.protocol_name,
        JLR_V2_FRAME_BITS,
        (unsigned long)instance->generic.serial,
        jlr_v2_btn_name(display_btn),
        (unsigned long)instance->generic.cnt);
}

// --- encoder ---
static size_t
    jlr_v2_emit_merge(LevelDuration* up, size_t i, size_t cap, bool level, uint32_t us) {
    if(i > 0 && level_duration_get_level(up[i - 1]) == level) {
        const uint32_t prev = level_duration_get_duration(up[i - 1]);
        up[i - 1] = level_duration_make(level, prev + us);
        return i;
    }
    if(i < cap) up[i++] = level_duration_make(level, us);
    return i;
}

// build_burst: preamble, sync, the Manchester frame, the gap (jlr_v2.rs:205-220).
static size_t jlr_v2_build_burst(
    LevelDuration* up,
    size_t index,
    size_t cap,
    const uint8_t frame[JLR_V2_FRAME_BYTES]) {
    for(uint16_t p = 0; p < JLR_V2_PREAMBLE_PAIRS; p++) {
        index = jlr_v2_emit_merge(up, index, cap, true, JLR_V2_PREAMBLE_US);
        index = jlr_v2_emit_merge(up, index, cap, false, JLR_V2_PREAMBLE_US);
    }
    index = jlr_v2_emit_merge(up, index, cap, true, JLR_V2_SYNC_US);
    index = jlr_v2_emit_merge(up, index, cap, false, JLR_V2_HALF_US);
    for(uint8_t k = 0; k < JLR_V2_FRAME_BYTES; k++) {
        for(int8_t i = 7; i >= 0; i--) {
            const bool bit = (frame[k] >> (uint8_t)i) & 1U;
            index = jlr_v2_emit_merge(up, index, cap, bit, JLR_V2_HALF_US);
            index = jlr_v2_emit_merge(up, index, cap, !bit, JLR_V2_HALF_US);
        }
    }
    index = jlr_v2_emit_merge(up, index, cap, false, JLR_V2_GAP_US);
    return index;
}

static uint8_t jlr_v2_select_button(uint8_t captured) {
    uint8_t code = captured;
    switch(subghz_custom_btn_get()) {
    case SUBGHZ_CUSTOM_BTN_UP:
        code = JLR_V2_BTN_LOCK;
        break;
    case SUBGHZ_CUSTOM_BTN_DOWN:
        code = JLR_V2_BTN_UNLOCK;
        break;
    case SUBGHZ_CUSTOM_BTN_LEFT:
        code = JLR_V2_BTN_TRUNK;
        break;
    case SUBGHZ_CUSTOM_BTN_OK:
    default:
        code = captured;
        break;
    }
    subghz_block_generic_global_button_override_get(&code);
    return code;
}

static bool jlr_v2_get_upload(SubGhzProtocolEncoderJlrV2* instance) {
    LevelDuration* up = instance->encoder.upload;
    const size_t cap = JLR_V2_UPLOAD_CAPACITY;

    const uint64_t data = instance->generic.data;
    const uint8_t id[4] = {
        jlr_v2_data_byte(data, 12),
        jlr_v2_data_byte(data, 13),
        jlr_v2_data_byte(data, 14),
        jlr_v2_data_byte(data, 15),
    };
    const uint8_t aux = jlr_v2_data_byte(data, 9);
    // Type byte: preserved from capture when available, else the header-gated 0x27.
    uint8_t typ = (uint8_t)(instance->generic.data_3 >> 40);
    if(typ == 0) typ = jlr_v2_header[4];

    const uint8_t captured_btn = (uint8_t)(jlr_v2_data_byte(data, 8) ^ id[0]);
    if(!subghz_custom_btn_has_original()) {
        subghz_custom_btn_set_original(captured_btn);
    }
    subghz_custom_btn_set_max(3);
    uint8_t button = jlr_v2_select_button(captured_btn);

    // Counter + 1 (presses), then << 1 into the 16-bit counter field (jlr_v2.rs:279).
    uint16_t presses = instance->generic.cnt;
    uint32_t next = (uint16_t)(presses + 1U);
    subghz_block_generic_global_counter_override_get(&next);
    presses = (uint16_t)next;
    const uint16_t ctr16 = (uint16_t)(presses << 1);

    const uint8_t flags_list[2] = {0x40U, 0x48U};
    size_t index = 0;
    uint8_t frame[JLR_V2_FRAME_BYTES];
    for(uint8_t s = 0; s < 2; s++) {
        jlr_v2_assemble(frame, id, typ, flags_list[s], aux, button, ctr16);
        index = jlr_v2_build_burst(up, index, cap, frame);
    }

    // Reflect the advanced press on the generic block (display / next send).
    uint64_t newdata = 0;
    jlr_v2_assemble(frame, id, typ, 0x40U, aux, button, ctr16);
    for(uint8_t k = 8; k < 16; k++) {
        newdata = (newdata << 8) | (uint64_t)frame[k];
    }
    instance->generic.data = newdata;
    instance->generic.btn = button;
    instance->generic.cnt = presses;
    instance->generic.data_count_bit = JLR_V2_KEY_BITS;

    instance->encoder.size_upload = index;
    return index > 0 && index <= cap;
}

void* subghz_protocol_encoder_jlr_v2_alloc(SubGhzEnvironment* environment) {
    UNUSED(environment);
    SubGhzProtocolEncoderJlrV2* instance = malloc(sizeof(SubGhzProtocolEncoderJlrV2));
    memset(instance, 0, sizeof(SubGhzProtocolEncoderJlrV2));
    instance->base.protocol = &subghz_protocol_jlr_v2;
    instance->generic.protocol_name = instance->base.protocol->name;
    instance->encoder.repeat = JLR_V2_REPEAT_DEFAULT;
    instance->encoder.size_upload = JLR_V2_UPLOAD_CAPACITY;
    instance->encoder.upload = malloc(instance->encoder.size_upload * sizeof(LevelDuration));
    instance->encoder.is_running = false;
    return instance;
}

void subghz_protocol_encoder_jlr_v2_free(void* context) {
    furi_check(context);
    SubGhzProtocolEncoderJlrV2* instance = context;
    free(instance->encoder.upload);
    free(instance);
}

SubGhzProtocolStatus
    subghz_protocol_encoder_jlr_v2_deserialize(void* context, FlipperFormat* flipper_format) {
    furi_check(context);
    SubGhzProtocolEncoderJlrV2* instance = context;
    SubGhzProtocolStatus ret = subghz_block_generic_deserialize(&instance->generic, flipper_format);
    if(ret != SubGhzProtocolStatusOk) return ret;
    if(instance->generic.data_count_bit != JLR_V2_KEY_BITS) {
        return SubGhzProtocolStatusErrorValueBitCount;
    }
    jlr_v2_parse_fields(&instance->generic);
    if(!subghz_custom_btn_has_original()) {
        subghz_custom_btn_set_original(instance->generic.btn);
    }
    subghz_custom_btn_set_max(3);
    flipper_format_read_uint32(flipper_format, "Repeat", (uint32_t*)&instance->encoder.repeat, 1);
    instance->encoder.front = 0;
    if(!jlr_v2_get_upload(instance)) return SubGhzProtocolStatusErrorEncoderGetUpload;
    instance->encoder.is_running = true;
    return SubGhzProtocolStatusOk;
}

void subghz_protocol_encoder_jlr_v2_stop(void* context) {
    SubGhzProtocolEncoderJlrV2* instance = context;
    instance->encoder.is_running = false;
    instance->encoder.front = 0;
}

LevelDuration subghz_protocol_encoder_jlr_v2_yield(void* context) {
    SubGhzProtocolEncoderJlrV2* instance = context;
    if(instance->encoder.repeat == 0 || !instance->encoder.is_running ||
       instance->encoder.size_upload == 0) {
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
