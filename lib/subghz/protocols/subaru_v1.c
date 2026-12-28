/* Subaru V1 Sub-GHz protocol (decoder + encoder) for Valkyrie firmware.
 *
 * Ported from KAT (KaraZajac/KAT) src/protocols/subaru_v1.rs, authored by .kara.
 * KAT is licensed BSD-3-Clause; this C port is an authorized translation and the
 * original copyright/attribution to .kara is retained here.
 *
 * Target key: US 2012-2019 Subaru remote-head key, FCC ID CWTWB1U811, 315 MHz.
 * Distinct from the existing EU/AU PWM "subaru" protocol.
 *
 * Air format (subaru_v1.rs lines 5-22):
 *   OOK / AM, Manchester with a 122us half-bit (244us bit). A press sends three
 *   copies. Copy 1 opens with ~527 alternating 244us pulses (HIGH first); copies
 *   2 and 3 open with 63. The 57-bit frame follows the preamble's last HIGH
 *   directly: a start bit 0, then 7 bytes MSB-first, '10' = 1 and '01' = 0 in
 *   half-bit order. A LOW of ~1.34ms ends each copy.
 *
 * Frame, 7 bytes b0..b6 (subaru_v1.rs lines 12-22, 102-135):
 *   b0..b2 : 24-bit key ID (serial)
 *   b3 high nibble : button; b3 low nibble + b4 + b5 : 20-bit counter, +1 per press
 *   b6 = (b0 ^ b1 ^ b2 ^ b3 ^ b4 ^ b5) + 1 (mod 256)  -- the check byte
 *   Buttons (native nibble): 1 Lock, 2 Unlock, 0xB Trunk, 0xA Panic.
 *
 * generic.data holds the 56 bits b0..b6 (fits in uint64), generic.data_count_bit
 * is 56, generic.serial / generic.btn (native nibble) / generic.cnt (20-bit).
 */

#include "subaru_v1.h"

#include "../blocks/decoder.h"
#include "../blocks/encoder.h"
#include "../blocks/generic.h"

#include "../blocks/custom_btn_i.h"

#include <string.h>

/* Timings, subaru_v1.rs lines 55-75. */
#define SUBARU_V1_TE_HALF      122U /* half-bit, us (rs:56) */
#define SUBARU_V1_PRE_NOM      244U /* preamble pulse = two half-bits (rs:58) */
#define SUBARU_V1_PRE_MIN      185U /* preamble accept range 185..305 (rs:59-60) */
#define SUBARU_V1_PRE_MAX      305U
#define SUBARU_V1_HALF_MIN     45U /* one half-bit accept range 45..185 (rs:62-63) */
#define SUBARU_V1_HALF_MAX     185U
#define SUBARU_V1_PREAMBLE_MIN 20U /* preamble pulses needed before a frame (rs:65) */
#define SUBARU_V1_GAP_US       1340U /* silence after the last bit of a copy (rs:67) */
#define SUBARU_V1_PRE_FIRST    527U /* preamble pulses, copy 1 (rs:70) */
#define SUBARU_V1_PRE_REPEAT   63U /* preamble pulses, copies 2/3 (rs:71) */
#define SUBARU_V1_COPIES       3U /* (rs:72) */

#define SUBARU_V1_FRAME_BITS    57U /* start bit + 56 data bits (rs:74) */
#define SUBARU_V1_DATA_BITS     56U /* stored data bit count (rs:75 MIN_COUNT_BIT) */
#define SUBARU_V1_HALVES        (2U * SUBARU_V1_FRAME_BITS) /* 114 half-bits */

#define SUBARU_V1_SERIAL_MASK 0x00FFFFFFUL /* 24-bit key ID */
#define SUBARU_V1_CNT_MASK    0x000FFFFFUL /* 20-bit counter */

#define SUBARU_V1_REPEAT_DEFAULT  1 /* upload already carries all 3 copies */
#define SUBARU_V1_UPLOAD_CAPACITY 2048

typedef enum {
    SubaruV1DecoderStepReset = 0,
    SubaruV1DecoderStepPreamble,
    SubaruV1DecoderStepData,
} SubaruV1DecoderStep;

struct SubGhzProtocolDecoderSubaruV1 {
    SubGhzProtocolDecoderBase base;

    SubGhzBlockDecoder decoder;
    SubGhzBlockGeneric generic;

    uint16_t preamble;
    /* half-bit levels read so far: bit k holds half-bit k (rs:95-98). */
    uint64_t halves_hi; /* half-bits 0..63 */
    uint64_t halves_lo; /* half-bits 64..113 */
    uint32_t count;
};

struct SubGhzProtocolEncoderSubaruV1 {
    SubGhzProtocolEncoderBase base;

    SubGhzProtocolBlockEncoder encoder;
    SubGhzBlockGeneric generic;
};

static void subaru_v1_reset_soft(SubGhzProtocolDecoderSubaruV1* instance);
static void subaru_v1_parse_fields(SubGhzBlockGeneric* instance);
static void subaru_v1_rebuild_payload(SubGhzBlockGeneric* instance);

const SubGhzProtocolDecoder subghz_protocol_subaru_v1_decoder = {
    .alloc = subghz_protocol_decoder_subaru_v1_alloc,
    .free = subghz_protocol_decoder_subaru_v1_free,
    .feed = subghz_protocol_decoder_subaru_v1_feed,
    .reset = subghz_protocol_decoder_subaru_v1_reset,
    .get_hash_data = subghz_protocol_decoder_subaru_v1_get_hash_data,
    .serialize = subghz_protocol_decoder_subaru_v1_serialize,
    .deserialize = subghz_protocol_decoder_subaru_v1_deserialize,
    .get_string = subghz_protocol_decoder_subaru_v1_get_string,
};

const SubGhzProtocolEncoder subghz_protocol_subaru_v1_encoder = {
    .alloc = subghz_protocol_encoder_subaru_v1_alloc,
    .free = subghz_protocol_encoder_subaru_v1_free,
    .deserialize = subghz_protocol_encoder_subaru_v1_deserialize,
    .stop = subghz_protocol_encoder_subaru_v1_stop,
    .yield = subghz_protocol_encoder_subaru_v1_yield,
};

const SubGhzProtocol subghz_protocol_subaru_v1 = {
    .name = SUBGHZ_PROTOCOL_SUBARU_V1_NAME,
    .type = SubGhzProtocolTypeDynamic,
    /* 315 MHz, AM/OOK (rs:36 encoding Manchester, rs:37 rf AM, rs:41 preset AM650). */
    .flag = SubGhzProtocolFlag_315 | SubGhzProtocolFlag_AM | SubGhzProtocolFlag_Decodable |
            SubGhzProtocolFlag_Load | SubGhzProtocolFlag_Save | SubGhzProtocolFlag_Send,
    .decoder = &subghz_protocol_subaru_v1_decoder,
    .encoder = &subghz_protocol_subaru_v1_encoder,
};

/* ---- frame helpers (subaru_v1.rs lines 102-135) ---- */

/* check byte over b0..b5: XOR then +1 (rs:102-104). */
static uint8_t subaru_v1_check_byte(const uint8_t* b) {
    uint8_t a = 0;
    for(uint8_t i = 0; i < 6; i++) a ^= b[i];
    return (uint8_t)(a + 1U);
}

static void subaru_v1_bytes_of(uint64_t data, uint8_t* b) {
    for(uint8_t i = 0; i < 7; i++) {
        b[6 - i] = (uint8_t)(data >> (8U * i));
    }
}

static uint64_t subaru_v1_data_of(const uint8_t* b) {
    uint64_t a = 0;
    for(uint8_t i = 0; i < 7; i++) a = (a << 8) | b[i];
    return a;
}

/* build a 56-bit frame for (serial, btn, 20-bit cnt) with fresh check byte (rs:125-135). */
static uint64_t subaru_v1_build_data(uint32_t serial, uint8_t btn, uint32_t cnt) {
    uint8_t b[7];
    b[0] = (uint8_t)(serial >> 16);
    b[1] = (uint8_t)(serial >> 8);
    b[2] = (uint8_t)serial;
    b[3] = (uint8_t)((btn << 4) | ((cnt >> 16) & 0x0FU));
    b[4] = (uint8_t)(cnt >> 8);
    b[5] = (uint8_t)cnt;
    b[6] = subaru_v1_check_byte(b);
    return subaru_v1_data_of(b);
}

/* check byte holds (rs:157-158, 198). */
static bool subaru_v1_crc_valid(uint64_t data) {
    uint8_t b[7];
    subaru_v1_bytes_of(data, b);
    return subaru_v1_check_byte(b) == b[6];
}

/* fields <- data (rs:115-122). */
static void subaru_v1_parse_fields(SubGhzBlockGeneric* instance) {
    uint8_t b[7];
    subaru_v1_bytes_of(instance->data, b);
    instance->serial = ((uint32_t)b[0] << 16) | ((uint32_t)b[1] << 8) | b[2];
    instance->btn = (uint8_t)(b[3] >> 4);
    instance->cnt = (((uint32_t)(b[3] & 0x0FU)) << 16) | ((uint32_t)b[4] << 8) | b[5];
    instance->data_count_bit = SUBARU_V1_DATA_BITS;
    instance->te = SUBARU_V1_TE_HALF;
    instance->crc_check = subaru_v1_crc_valid(instance->data) ? 1 : 0;
}

/* data <- fields, recomputing the check byte (rs:125-135). */
static void subaru_v1_rebuild_payload(SubGhzBlockGeneric* instance) {
    instance->data = subaru_v1_build_data(
        instance->serial & SUBARU_V1_SERIAL_MASK,
        instance->btn & 0x0FU,
        instance->cnt & SUBARU_V1_CNT_MASK);
    instance->data_count_bit = SUBARU_V1_DATA_BITS;
    instance->te = SUBARU_V1_TE_HALF;
}

/* Map a pressed D-pad direction to the Subaru button nibble for the on-screen preview.
 * Mirrors the encoder switch: Up=Lock(0x1) Down=Unlock(0x2) Left=Trunk(0xB) Right=Panic(0xA). */
static uint8_t subaru_v1_ui_button(uint8_t custom, uint8_t original_btn) {
    switch(custom) {
    case SUBGHZ_CUSTOM_BTN_UP:
        return 0x1;
    case SUBGHZ_CUSTOM_BTN_DOWN:
        return 0x2;
    case SUBGHZ_CUSTOM_BTN_LEFT:
        return 0xB;
    case SUBGHZ_CUSTOM_BTN_RIGHT:
        return 0xA;
    case SUBGHZ_CUSTOM_BTN_OK:
    default:
        return original_btn;
    }
}

/* native button nibble -> name (rs:44-53). */
static const char* subaru_v1_btn_name(uint8_t code) {
    switch(code) {
    case 0x1:
        return "Lock";
    case 0x2:
        return "Unlock";
    case 0xB:
        return "Trunk";
    case 0xA:
        return "Panic";
    default:
        return "Other";
    }
}

/* ---- decoder half-bit accumulator (subaru_v1.rs lines 168-199) ---- */

static bool subaru_v1_get_half(const SubGhzProtocolDecoderSubaruV1* instance, uint32_t i) {
    if(i < 64) return (instance->halves_hi >> i) & 1U;
    return (instance->halves_lo >> (i - 64U)) & 1U;
}

static void subaru_v1_set_half(SubGhzProtocolDecoderSubaruV1* instance, uint32_t i) {
    if(i < 64)
        instance->halves_hi |= (1ULL << i);
    else
        instance->halves_lo |= (1ULL << (i - 64U));
}

/* append one half-bit level; false when it completes an invalid pair -- the first
 * pair must be '01' (the start bit) and every pair must be Manchester (rs:168-181). */
static bool subaru_v1_push_half(SubGhzProtocolDecoderSubaruV1* instance, bool level) {
    if(instance->count >= SUBARU_V1_HALVES) return false;
    if(level) subaru_v1_set_half(instance, instance->count);
    instance->count++;
    if((instance->count % 2U) == 1U) return true;
    bool first = subaru_v1_get_half(instance, instance->count - 2U);
    return (first != level) && (instance->count != 2U || level);
}

/* the frame, once all 114 half-bits are in and start bit + check byte hold (rs:184-199). */
static void subaru_v1_finish(SubGhzProtocolDecoderSubaruV1* instance) {
    bool ok = (instance->count == SUBARU_V1_HALVES);
    uint64_t data = 0;
    if(ok) {
        /* bit k of the frame (k = 1..56) is the first half of pair k: '10' = 1 (rs:189-191). */
        for(uint32_t k = 1; k < SUBARU_V1_FRAME_BITS; k++) {
            data = (data << 1) | (subaru_v1_get_half(instance, 2U * k) ? 1ULL : 0ULL);
        }
    }

    if(ok && subaru_v1_crc_valid(data)) {
        instance->generic.data = data;
        instance->generic.data_2 = 0;
        instance->generic.data_count_bit = SUBARU_V1_DATA_BITS;
        subaru_v1_parse_fields(&instance->generic);
        if(!subghz_custom_btn_has_original()) {
            subghz_custom_btn_set_original(instance->generic.btn);
            subghz_custom_btn_set_max(4);
        }
        if(instance->base.callback) {
            instance->base.callback(&instance->base, instance->base.context);
        }
    }
    subaru_v1_reset_soft(instance);
}

/* ---- decoder lifecycle ---- */

void* subghz_protocol_decoder_subaru_v1_alloc(SubGhzEnvironment* environment) {
    UNUSED(environment);
    SubGhzProtocolDecoderSubaruV1* instance = malloc(sizeof(SubGhzProtocolDecoderSubaruV1));
    memset(instance, 0, sizeof(SubGhzProtocolDecoderSubaruV1));
    instance->base.protocol = &subghz_protocol_subaru_v1;
    instance->generic.protocol_name = instance->base.protocol->name;
    subaru_v1_reset_soft(instance);
    return instance;
}

void subghz_protocol_decoder_subaru_v1_free(void* context) {
    furi_check(context);
    free(context);
}

static void subaru_v1_reset_soft(SubGhzProtocolDecoderSubaruV1* instance) {
    instance->decoder.parser_step = SubaruV1DecoderStepReset;
    instance->decoder.decode_data = 0;
    instance->decoder.decode_count_bit = 0;
    instance->preamble = 0;
    instance->halves_hi = 0;
    instance->halves_lo = 0;
    instance->count = 0;
}

void subghz_protocol_decoder_subaru_v1_reset(void* context) {
    furi_check(context);
    subaru_v1_reset_soft(context);
}

/* feed FSM, subaru_v1.rs lines 280-329. */
void subghz_protocol_decoder_subaru_v1_feed(void* context, bool level, uint32_t duration) {
    furi_check(context);
    SubGhzProtocolDecoderSubaruV1* instance = context;

    const bool is_pre = (duration >= SUBARU_V1_PRE_MIN) && (duration < SUBARU_V1_PRE_MAX);
    const bool is_half = (duration >= SUBARU_V1_HALF_MIN) && (duration < SUBARU_V1_HALF_MAX);

    switch(instance->decoder.parser_step) {
    case SubaruV1DecoderStepReset:
        if(is_pre) {
            instance->preamble = 1;
            instance->decoder.parser_step = SubaruV1DecoderStepPreamble;
        }
        break;

    case SubaruV1DecoderStepPreamble:
        if(is_pre) {
            if(instance->preamble < UINT16_MAX) instance->preamble++;
        } else if(instance->preamble >= SUBARU_V1_PREAMBLE_MIN && !level && is_half) {
            /* the start bit's LOW half: the frame begins (rs:292-300). */
            instance->halves_hi = 0;
            instance->halves_lo = 0;
            instance->count = 0;
            instance->decoder.parser_step = SubaruV1DecoderStepData;
            subaru_v1_push_half(instance, false);
        } else {
            subaru_v1_reset_soft(instance);
        }
        break;

    case SubaruV1DecoderStepData:
        if(duration >= SUBARU_V1_PRE_MAX) {
            /* the gap: its first half-bit is the last bit's second half when LOW (rs:306-310). */
            if(subaru_v1_push_half(instance, level)) {
                subaru_v1_finish(instance);
            } else {
                subaru_v1_reset_soft(instance);
            }
        } else if(is_half) {
            if(!subaru_v1_push_half(instance, level)) subaru_v1_reset_soft(instance);
        } else if(is_pre) {
            if(!(subaru_v1_push_half(instance, level) && subaru_v1_push_half(instance, level))) {
                subaru_v1_reset_soft(instance);
            }
        } else {
            subaru_v1_reset_soft(instance);
        }
        if(instance->decoder.parser_step == SubaruV1DecoderStepData &&
           instance->count == SUBARU_V1_HALVES) {
            subaru_v1_finish(instance);
        }
        break;

    default:
        subaru_v1_reset_soft(instance);
        break;
    }

    instance->decoder.te_last = duration;
}

uint8_t subghz_protocol_decoder_subaru_v1_get_hash_data(void* context) {
    furi_check(context);
    SubGhzProtocolDecoderSubaruV1* instance = context;
    uint64_t mix = instance->generic.data;
    return (uint8_t)(mix ^ (mix >> 8) ^ (mix >> 16) ^ (mix >> 24) ^ (mix >> 32) ^ (mix >> 40) ^
                     (mix >> 48));
}

SubGhzProtocolStatus subghz_protocol_decoder_subaru_v1_serialize(
    void* context,
    FlipperFormat* flipper_format,
    SubGhzRadioPreset* preset) {
    furi_check(context);
    SubGhzProtocolDecoderSubaruV1* instance = context;
    return subghz_block_generic_serialize(&instance->generic, flipper_format, preset);
}

SubGhzProtocolStatus
    subghz_protocol_decoder_subaru_v1_deserialize(void* context, FlipperFormat* flipper_format) {
    furi_check(context);
    SubGhzProtocolDecoderSubaruV1* instance = context;
    SubGhzProtocolStatus ret = subghz_block_generic_deserialize(&instance->generic, flipper_format);
    if(ret == SubGhzProtocolStatusOk) {
        if(instance->generic.data_count_bit == SUBARU_V1_DATA_BITS &&
           subaru_v1_crc_valid(instance->generic.data)) {
            subaru_v1_parse_fields(&instance->generic);
        } else {
            ret = SubGhzProtocolStatusErrorValueBitCount;
        }
    }
    return ret;
}

void subghz_protocol_decoder_subaru_v1_get_string(void* context, FuriString* output) {
    furi_check(context);
    SubGhzProtocolDecoderSubaruV1* instance = context;
    subaru_v1_parse_fields(&instance->generic);

    subghz_block_generic_global.btn_is_available = true;
    subghz_block_generic_global.cnt_is_available = true;
    subghz_block_generic_global.btn_length_bit = 4;
    subghz_block_generic_global.cnt_length_bit = 20;
    subghz_block_generic_global.current_btn = instance->generic.btn;
    subghz_block_generic_global.current_cnt = instance->generic.cnt;
    if(!subghz_custom_btn_has_original()) {
        subghz_custom_btn_set_original(instance->generic.btn);
    }
    subghz_custom_btn_set_max(4);

    /* Preview the pressed D-pad button so the Btn line tracks the chosen direction. */
    uint8_t display_btn = instance->generic.btn;
    uint8_t custom_btn_id = subghz_custom_btn_get();
    if(custom_btn_id != SUBGHZ_CUSTOM_BTN_OK) {
        display_btn = subaru_v1_ui_button(custom_btn_id, instance->generic.btn);
    }

    furi_string_cat_printf(
        output,
        "%s 56bit\r\n"
        "Sn:%06lX\r\n"
        "Btn:%s(%X) Cnt:%05lX",
        instance->generic.protocol_name,
        (unsigned long)(instance->generic.serial & SUBARU_V1_SERIAL_MASK),
        subaru_v1_btn_name(display_btn),
        display_btn & 0x0FU,
        (unsigned long)(instance->generic.cnt & SUBARU_V1_CNT_MASK));
}

/* ---- encoder (subaru_v1.rs lines 202-234, 335-342) ---- */

static size_t subaru_v1_emit(LevelDuration* up, size_t i, size_t cap, bool level, uint32_t us) {
    if(i < cap) up[i++] = level_duration_make(level, us);
    return i;
}

/* rebuild the pulses from the stored frame, exactly as upload() in subaru_v1.rs (202-234). */
static size_t subaru_v1_build_upload(LevelDuration* up, size_t cap, const SubGhzBlockGeneric* g) {
    /* half-bit levels of a copy's frame: start bit 0 -> '01', then 56 data bits (rs:204-209). */
    bool halves[SUBARU_V1_HALVES];
    halves[0] = false;
    halves[1] = true;
    uint32_t h = 2;
    for(int8_t bit = (int8_t)(SUBARU_V1_DATA_BITS - 1); bit >= 0; bit--) {
        bool one = (g->data >> (uint8_t)bit) & 1ULL;
        halves[h++] = one; /* '10' = 1, '01' = 0 */
        halves[h++] = !one;
    }

    size_t index = 0;
    for(uint32_t copy = 0; copy < SUBARU_V1_COPIES; copy++) {
        uint32_t n = (copy == 0) ? SUBARU_V1_PRE_FIRST : SUBARU_V1_PRE_REPEAT;
        /* preamble: alternating 244us pulses, HIGH first (rs:211-215). */
        for(uint32_t i = 0; i < n; i++) {
            index = subaru_v1_emit(up, index, cap, (i % 2U) == 0U, SUBARU_V1_PRE_NOM);
        }
        /* run-length emit the half-bit levels (rs:216-228). */
        uint32_t i = 0;
        while(i < SUBARU_V1_HALVES) {
            uint32_t run = 1;
            while(i + run < SUBARU_V1_HALVES && halves[i + run] == halves[i]) run++;
            uint32_t d = run * SUBARU_V1_TE_HALF;
            if((i + run == SUBARU_V1_HALVES) && !halves[i]) {
                d += SUBARU_V1_GAP_US; /* the last LOW half runs into the gap (rs:223-224) */
            }
            index = subaru_v1_emit(up, index, cap, halves[i], d);
            i += run;
        }
        /* if the frame ends on a HIGH half, the gap is its own LOW pulse (rs:229-231). */
        if(halves[SUBARU_V1_HALVES - 1]) {
            index = subaru_v1_emit(up, index, cap, false, SUBARU_V1_GAP_US);
        }
    }
    return index;
}

static bool subaru_v1_get_upload(SubGhzProtocolEncoderSubaruV1* instance) {
    LevelDuration* up = instance->encoder.upload;
    const size_t cap = SUBARU_V1_UPLOAD_CAPACITY;

    /* roll the plaintext counter if the app supplied an override, else replay (rs:247-255,
     * 335-342): rebuilding regenerates the check byte so the sent frame stays valid. */
    uint8_t btn = instance->generic.btn;
    if(!subghz_custom_btn_has_original()) {
        subghz_custom_btn_set_original(btn);
        subghz_custom_btn_set_max(4);
    }
    bool rebuild = false;
    // D-pad -> button (Valkyrie map_get is a no-op, map the id directly):
    // Up=Lock(0x1) Down=Unlock(0x2) Left=Trunk(0xB) Right=Panic(0xA).
    {
        uint8_t code = 0;
        switch(subghz_custom_btn_get()) {
        case SUBGHZ_CUSTOM_BTN_UP:
            code = 0x1;
            break;
        case SUBGHZ_CUSTOM_BTN_DOWN:
            code = 0x2;
            break;
        case SUBGHZ_CUSTOM_BTN_LEFT:
            code = 0xB;
            break;
        case SUBGHZ_CUSTOM_BTN_RIGHT:
            code = 0xA;
            break;
        default:
            break;
        }
        if(code != 0 && code != instance->generic.btn) {
            instance->generic.btn = code;
            btn = code;
            rebuild = true;
        }
    }
    if(subghz_block_generic_global_button_override_get(&btn)) {
        instance->generic.btn = btn & 0x0FU;
        rebuild = true;
    }
    if(subghz_block_generic_global_counter_override_get(&instance->generic.cnt)) {
        instance->generic.cnt &= SUBARU_V1_CNT_MASK;
    } else {
        /* Full rolling emulation: advance the plaintext counter every send so each
         * emitted frame is the fob's next valid code. subaru_v1_rebuild_payload()
         * recomputes the check byte; the advanced counter lives in the instance
         * struct across the hold (cnt_is_available re-arm). */
        instance->generic.cnt = (instance->generic.cnt + 1U) & SUBARU_V1_CNT_MASK;
    }
    rebuild = true;
    if(rebuild) subaru_v1_rebuild_payload(&instance->generic);

    size_t index = subaru_v1_build_upload(up, cap, &instance->generic);
    instance->encoder.size_upload = index;
    return index > 0 && index < cap;
}

void* subghz_protocol_encoder_subaru_v1_alloc(SubGhzEnvironment* environment) {
    UNUSED(environment);
    SubGhzProtocolEncoderSubaruV1* instance = malloc(sizeof(SubGhzProtocolEncoderSubaruV1));
    memset(instance, 0, sizeof(SubGhzProtocolEncoderSubaruV1));
    instance->base.protocol = &subghz_protocol_subaru_v1;
    instance->generic.protocol_name = instance->base.protocol->name;
    instance->encoder.repeat = SUBARU_V1_REPEAT_DEFAULT;
    instance->encoder.size_upload = SUBARU_V1_UPLOAD_CAPACITY;
    instance->encoder.upload = malloc(instance->encoder.size_upload * sizeof(LevelDuration));
    instance->encoder.is_running = false;
    return instance;
}

void subghz_protocol_encoder_subaru_v1_free(void* context) {
    furi_check(context);
    SubGhzProtocolEncoderSubaruV1* instance = context;
    free(instance->encoder.upload);
    free(instance);
}

SubGhzProtocolStatus
    subghz_protocol_encoder_subaru_v1_deserialize(void* context, FlipperFormat* flipper_format) {
    furi_check(context);
    SubGhzProtocolEncoderSubaruV1* instance = context;
    SubGhzProtocolStatus ret = subghz_block_generic_deserialize(&instance->generic, flipper_format);
    if(ret != SubGhzProtocolStatusOk) return ret;
    if(instance->generic.data_count_bit != SUBARU_V1_DATA_BITS) {
        return SubGhzProtocolStatusErrorValueBitCount;
    }
    if(!subaru_v1_crc_valid(instance->generic.data)) {
        return SubGhzProtocolStatusErrorValueBitCount;
    }
    subaru_v1_parse_fields(&instance->generic);
    if(!subghz_custom_btn_has_original()) {
        subghz_custom_btn_set_original(instance->generic.btn);
        subghz_custom_btn_set_max(4);
    }
    flipper_format_read_uint32(flipper_format, "Repeat", (uint32_t*)&instance->encoder.repeat, 1);
    instance->encoder.front = 0;
    if(!subaru_v1_get_upload(instance)) return SubGhzProtocolStatusErrorEncoderGetUpload;
    instance->encoder.is_running = true;
    return SubGhzProtocolStatusOk;
}

void subghz_protocol_encoder_subaru_v1_stop(void* context) {
    SubGhzProtocolEncoderSubaruV1* instance = context;
    instance->encoder.is_running = false;
    instance->encoder.front = 0;
}

LevelDuration subghz_protocol_encoder_subaru_v1_yield(void* context) {
    SubGhzProtocolEncoderSubaruV1* instance = context;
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
