/*
 * PPA (Brazil) gate / garage-door remotes. Decode and transmit.
 *
 * Two kinds of remote share one air format: a static remote that repeats a single 28-bit code,
 * and a rolling remote whose press is that 28-bit SLOW word followed by a faster 28-bit FAST word
 * carrying an 11-bit press counter under a per-remote mask. There is no secret key and no checksum
 * (only the 0x5 / 0x8 low-nibble markers); the rolling payload is base(serial) XOR L(n), where L
 * is a deterministic GF(2) counter table and base(serial) a per-remote mask derived from the
 * serial (CRC-8, poly 0x31), so the next valid code is fully determined by the capture.
 *
 * Native C port for Valkyrie firmware of KAT's own PPA decoder+encoder.
 * Source: KaraZajac/KAT, src/protocols/ppa.rs (BSD-3-Clause), itself a port of Unleashed
 * lib/subghz/protocols/ppa.c (xMasterX). Air timings, the L(n) basis + left-inverse tables, the
 * base-mask CRC derivation, framing, bit windows and counter advance all translated faithfully
 * from that file; rust line references are cited in the comments.
 * Original authors: xMasterX (Unleashed) / .kara (KAT). KAT is BSD-3-Clause; attribution preserved.
 *
 * Structural template: lib/subghz/protocols/mercedes_v1.c and vw_1.c (decoder FSM, encoder
 * get_upload/yield, alloc/free, serialize/deserialize, get_string, SubGhzBlockGeneric, custom_btn,
 * the three registration structs).
 */

#include "ppa.h"

#include "../blocks/decoder.h"
#include "../blocks/encoder.h"
#include "../blocks/generic.h"

#include "../blocks/custom_btn_i.h"

#include <string.h>

// --- air format, from ppa.rs:79-109 ---
#define PPA_FRAME_BITS   28
#define PPA_STATIC_BITS  28
#define PPA_ROLLING_BITS 56
#define PPA_TE_SLOW      500U
#define PPA_TE_FAST      250U
#define PPA_GAP_SLOW     12260U
#define PPA_GAP_FAST     6280U
// A LOW this long ends a frame (ppa.rs:88).
#define PPA_GAP_FAST_MIN 4500U
// The gap a SLOW frame needs before its pilot (ppa.rs:90).
#define PPA_GAP_SLOW_MIN 8500U
// A gap past this ends the press; a static remote with 5-6 frames is reported there (ppa.rs:92).
#define PPA_GAP_BURST_END 20000U
// A gap past this forgets the press (ppa.rs:94).
#define PPA_GAP_RESET   40000U
#define PPA_SLOW_REPEATS 4
#define PPA_FAST_REPEATS 3
#define PPA_STATIC_REPEATS 8
#define PPA_STATIC_MIN_REP 5
#define PPA_STATIC_LIVE  7
#define PPA_ANTI_SLOW    0x5U
#define PPA_ANTI_FAST    0x8U
#define PPA_BTN_MASK     0x3U
#define PPA_CNT_MASK     0x7FFU
#define PPA_PAYLOAD_MASK 0xFFFFFFUL
#define PPA_WORD_MASK    0xFFFFFFFUL
#define PPA_SERIAL_MASK  0x3FFFFFUL

#define PPA_CNT_BITS     11
#define PPA_UPLOAD_CAPACITY 600
#define PPA_REPEAT_DEFAULT  1

// ppa_v_basis: L of each counter bit (ppa.rs:112-113).
static const uint32_t ppa_v_basis[PPA_CNT_BITS] = {
    0xCCA3E6,
    0xA7E18C,
    0x8258B9,
    0xC1ACDC,
    0xB17E11,
    0x0997F7,
    0x4D6305,
    0x7F81FC,
    0xFE7001,
    0x2E10FF,
    0x9788FF};

// ppa_v_inv: left-inverse rows over GF(2), parity(L(c) & row i) = bit i of c (ppa.rs:116).
static const uint16_t ppa_v_inv[PPA_CNT_BITS] = {
    0x025C,
    0x012E,
    0x01EE,
    0x018E,
    0x03E2,
    0x02D4,
    0x016A,
    0x01CC,
    0x0139,
    0x0B08,
    0x0B82};

typedef enum {
    PpaStepReset = 0,
    PpaStepPilot,
    PpaStepSaveLow,
    PpaStepCheckHigh,
} PpaStep;

struct SubGhzProtocolDecoderPpa {
    SubGhzProtocolDecoderBase base;

    SubGhzBlockDecoder decoder;
    SubGhzBlockGeneric generic;

    PpaStep step;
    uint64_t decode_data;
    uint8_t decode_count_bit;
    uint32_t te_last;
    uint32_t last_slow;
    uint32_t last_gap;
    uint8_t slow_repeats;
    bool is_fast;
    bool rolling_seen;
    bool fast_emitted;
    bool static_emitted;
};

struct SubGhzProtocolEncoderPpa {
    SubGhzProtocolEncoderBase base;

    SubGhzProtocolBlockEncoder encoder;
    SubGhzBlockGeneric generic;
};

const SubGhzProtocolDecoder subghz_protocol_ppa_decoder = {
    .alloc = subghz_protocol_decoder_ppa_alloc,
    .free = subghz_protocol_decoder_ppa_free,
    .feed = subghz_protocol_decoder_ppa_feed,
    .reset = subghz_protocol_decoder_ppa_reset,
    .get_hash_data = subghz_protocol_decoder_ppa_get_hash_data,
    .serialize = subghz_protocol_decoder_ppa_serialize,
    .deserialize = subghz_protocol_decoder_ppa_deserialize,
    .get_string = subghz_protocol_decoder_ppa_get_string,
};

const SubGhzProtocolEncoder subghz_protocol_ppa_encoder = {
    .alloc = subghz_protocol_encoder_ppa_alloc,
    .free = subghz_protocol_encoder_ppa_free,
    .deserialize = subghz_protocol_encoder_ppa_deserialize,
    .stop = subghz_protocol_encoder_ppa_stop,
    .yield = subghz_protocol_encoder_ppa_yield,
};

// rf: AM / OOK, PWM (Coding::Pwm, Rf::AM, preset AM650), 433 (ppa.rs:65-77).
const SubGhzProtocol subghz_protocol_ppa = {
    .name = SUBGHZ_PROTOCOL_PPA_NAME,
    .type = SubGhzProtocolTypeDynamic,
    .flag = SubGhzProtocolFlag_433 | SubGhzProtocolFlag_AM | SubGhzProtocolFlag_Decodable |
            SubGhzProtocolFlag_Load | SubGhzProtocolFlag_Save | SubGhzProtocolFlag_Send,
    .decoder = &subghz_protocol_ppa_decoder,
    .encoder = &subghz_protocol_ppa_encoder,
};

// --- deterministic rolling maths (ppa.rs:115-143) ---

static uint32_t ppa_absdiff(uint32_t a, uint32_t b) {
    return (a > b) ? (a - b) : (b - a);
}

static uint8_t ppa_popcount16(uint16_t v) {
    uint8_t c = 0;
    while(v) {
        c = (uint8_t)(c + (v & 1U));
        v = (uint16_t)(v >> 1);
    }
    return c;
}

// ppa_linear_mask: L(cnt) (ppa.rs:119-121).
static uint32_t ppa_linear_mask(uint16_t cnt) {
    uint32_t mask = 0;
    for(uint8_t i = 0; i < PPA_CNT_BITS; i++) {
        if((cnt >> i) & 1U) mask ^= ppa_v_basis[i];
    }
    return mask;
}

// ppa_solve_counter: the counter whose L matches diff's low 16 bits (ppa.rs:124-127).
static uint16_t ppa_solve_counter(uint32_t diff) {
    const uint16_t low16 = (uint16_t)diff;
    uint16_t cnt = 0;
    for(uint8_t i = 0; i < PPA_CNT_BITS; i++) {
        if(ppa_popcount16((uint16_t)(low16 & ppa_v_inv[i])) % 2U == 1U) {
            cnt = (uint16_t)(cnt | (1U << i));
        }
    }
    return cnt;
}

// CRC-8, MSB-first (common.rs:62-75).
static uint8_t ppa_crc8(const uint8_t* data, size_t len, uint8_t poly, uint8_t init) {
    uint8_t crc = init;
    for(size_t j = 0; j < len; j++) {
        crc ^= data[j];
        for(uint8_t b = 0; b < 8; b++) {
            if(crc & 0x80U) {
                crc = (uint8_t)((crc << 1) ^ poly);
            } else {
                crc = (uint8_t)(crc << 1);
            }
        }
    }
    return crc;
}

// ppa_base_mask: the remote's payload at counter 0 (ppa.rs:130-143).
static uint32_t ppa_base_mask(uint32_t serial) {
    serial &= PPA_SERIAL_MASK;
    if(serial == 0x23F7A0UL) return 0x173279UL;
    if(serial == 0x1D21BCUL) return 0x69C3EFUL;

    const uint8_t sb[3] = {
        (uint8_t)(serial >> 16),
        (uint8_t)(serial >> 8),
        (uint8_t)serial,
    };
    const uint8_t c0 = ppa_crc8(sb, 3, 0x31, 0x00);
    const uint8_t b0 = (uint8_t)(sb[2] ^ c0 ^ 0x20U);
    const uint8_t pair1[2] = {sb[1], c0};
    const uint8_t pair2[2] = {sb[2], c0};
    const uint8_t b1 = ppa_crc8(pair1, 2, 0x31, 0x00);
    const uint8_t b2 = (uint8_t)(ppa_crc8(pair2, 2, 0x31, 0x00) ^ 0xE2U);
    return ((uint32_t)b2 << 16) | ((uint32_t)b1 << 8) | (uint32_t)b0;
}

// ppa_pack_slow (ppa.rs:146-148).
static uint32_t ppa_pack_slow(uint32_t serial, uint8_t btn) {
    return ((serial & PPA_SERIAL_MASK) << 6) | ((uint32_t)(btn & PPA_BTN_MASK) << 4) | PPA_ANTI_SLOW;
}

// ppa_pack_rolling (ppa.rs:151-154).
static uint64_t ppa_pack_rolling(uint32_t serial, uint8_t btn, uint32_t payload) {
    const uint32_t fast = ((payload & PPA_PAYLOAD_MASK) << 4) | PPA_ANTI_FAST;
    return ((uint64_t)ppa_pack_slow(serial, btn) << PPA_FRAME_BITS) | (uint64_t)fast;
}

// What check_remote_controller reads from a 28- or 56-bit frame (ppa.rs:167-181).
// Returns false for an unsupported bit count. is_rolling / cnt only meaningful then.
static bool ppa_fields(
    uint64_t data,
    uint16_t bits,
    uint32_t* serial,
    uint8_t* btn,
    bool* is_rolling,
    uint16_t* cnt,
    uint32_t* origin) {
    uint32_t slow;
    if(bits == PPA_STATIC_BITS) {
        slow = (uint32_t)data & PPA_WORD_MASK;
    } else if(bits == PPA_ROLLING_BITS) {
        slow = (uint32_t)(data >> PPA_FRAME_BITS) & PPA_WORD_MASK;
    } else {
        return false;
    }
    *serial = (slow >> 6) & PPA_SERIAL_MASK;
    *btn = (uint8_t)((slow >> 4) & PPA_BTN_MASK);
    if(bits == PPA_STATIC_BITS) {
        *is_rolling = false;
        *cnt = 0;
        *origin = 0;
        return true;
    }
    const uint32_t payload = ((uint32_t)data & PPA_WORD_MASK) >> 4 & PPA_PAYLOAD_MASK;
    const uint16_t c = ppa_solve_counter(payload ^ ppa_base_mask(*serial));
    *is_rolling = true;
    *cnt = c;
    *origin = (payload ^ ppa_linear_mask(c)) & PPA_PAYLOAD_MASK;
    return true;
}

static void ppa_parse_fields(SubGhzBlockGeneric* instance) {
    uint32_t serial = 0, origin = 0;
    uint8_t btn = 0;
    bool is_rolling = false;
    uint16_t cnt = 0;
    if(!ppa_fields(
           instance->data, instance->data_count_bit, &serial, &btn, &is_rolling, &cnt, &origin)) {
        return;
    }
    instance->serial = serial;
    instance->btn = btn;
    instance->cnt = is_rolling ? cnt : 0;
    instance->te = is_rolling ? PPA_TE_FAST : PPA_TE_SLOW;
}

static const char* ppa_btn_name(uint8_t btn) {
    switch(btn & PPA_BTN_MASK) {
    case 0:
        return "0";
    case 1:
        return "1";
    case 2:
        return "2";
    default:
        return "3";
    }
}

// --- decoder ---
static void ppa_reset_soft(SubGhzProtocolDecoderPpa* instance) {
    instance->step = PpaStepReset;
    instance->decode_data = 0;
    instance->decode_count_bit = 0;
    instance->te_last = 0;
    instance->last_slow = 0;
    instance->last_gap = 0;
    instance->slow_repeats = 0;
    instance->is_fast = false;
    instance->rolling_seen = false;
    instance->fast_emitted = false;
    instance->static_emitted = false;
    instance->decoder.decode_data = 0;
    instance->decoder.decode_count_bit = 0;
}

// clear(): the press state; the bits in progress are left (ppa.rs:267-276).
static void ppa_clear(SubGhzProtocolDecoderPpa* instance) {
    instance->step = PpaStepReset;
    instance->last_slow = 0;
    instance->last_gap = 0;
    instance->slow_repeats = 0;
    instance->is_fast = false;
    instance->rolling_seen = false;
    instance->fast_emitted = false;
    instance->static_emitted = false;
}

void* subghz_protocol_decoder_ppa_alloc(SubGhzEnvironment* environment) {
    UNUSED(environment);
    SubGhzProtocolDecoderPpa* instance = malloc(sizeof(SubGhzProtocolDecoderPpa));
    memset(instance, 0, sizeof(SubGhzProtocolDecoderPpa));
    instance->base.protocol = &subghz_protocol_ppa;
    instance->generic.protocol_name = instance->base.protocol->name;
    ppa_reset_soft(instance);
    return instance;
}

void subghz_protocol_decoder_ppa_free(void* context) {
    furi_check(context);
    free(context);
}

void subghz_protocol_decoder_ppa_reset(void* context) {
    furi_check(context);
    ppa_reset_soft(context);
}

static void ppa_emit(SubGhzProtocolDecoderPpa* instance, uint64_t data, uint16_t bits) {
    instance->generic.data = data;
    instance->generic.data_count_bit = bits;
    ppa_parse_fields(&instance->generic);
    if(!subghz_custom_btn_has_original()) {
        subghz_custom_btn_set_original(instance->generic.btn);
    }
    subghz_custom_btn_set_max(4);
    if(instance->base.callback) {
        instance->base.callback(&instance->base, instance->base.context);
    }
}

// The frame that ended at a gap: counted, and maybe reported (ppa.rs:279-311). Returns true when
// a frame was emitted.
static bool ppa_frame_done(SubGhzProtocolDecoderPpa* instance) {
    if(instance->step != PpaStepSaveLow || instance->decode_count_bit != PPA_FRAME_BITS) {
        return false;
    }
    const uint32_t word = (uint32_t)instance->decode_data & PPA_WORD_MASK;
    if(!instance->is_fast) {
        if((word & 0xFU) != PPA_ANTI_SLOW) return false;
        if(instance->slow_repeats > 0 && word == instance->last_slow) {
            if(instance->slow_repeats < 0xFF) instance->slow_repeats++;
        } else {
            instance->last_slow = word;
            instance->slow_repeats = 1;
            instance->rolling_seen = false;
            instance->static_emitted = false;
        }
        instance->fast_emitted = false;
        // 7 identical SLOW frames with no FAST frame is a static remote (ppa.rs:297-302).
        if(!instance->rolling_seen && instance->slow_repeats >= PPA_STATIC_LIVE) {
            instance->static_emitted = true;
            ppa_emit(instance, (uint64_t)instance->last_slow, PPA_STATIC_BITS);
            return true;
        }
    } else if((word & 0xFU) == PPA_ANTI_FAST && instance->slow_repeats > 0) {
        instance->rolling_seen = true;
        if(!instance->fast_emitted) {
            instance->fast_emitted = true;
            ppa_emit(
                instance,
                ((uint64_t)instance->last_slow << PPA_FRAME_BITS) | (uint64_t)word,
                PPA_ROLLING_BITS);
            return true;
        }
    }
    return false;
}

void subghz_protocol_decoder_ppa_feed(void* context, bool level, uint32_t duration) {
    furi_check(context);
    SubGhzProtocolDecoderPpa* instance = context;

    // A LOW long enough ends the frame in progress and opens the next (ppa.rs:343-366).
    if(!level && duration >= PPA_GAP_FAST_MIN) {
        bool emitted = ppa_frame_done(instance);
        if(!emitted && duration > PPA_GAP_BURST_END) {
            if(!instance->rolling_seen && !instance->static_emitted &&
               instance->slow_repeats >= PPA_STATIC_MIN_REP) {
                instance->static_emitted = true;
                ppa_emit(instance, (uint64_t)instance->last_slow, PPA_STATIC_BITS);
                emitted = true;
            }
            if(!emitted && duration > PPA_GAP_RESET) {
                instance->slow_repeats = 0;
                instance->rolling_seen = false;
                instance->fast_emitted = false;
                instance->static_emitted = false;
            }
        }
        if(emitted) {
            ppa_clear(instance);
        }
        instance->last_gap = duration;
        instance->step = PpaStepPilot;
        instance->te_last = duration;
        return;
    }

    switch(instance->step) {
    case PpaStepReset:
        break;

    case PpaStepPilot:
        if(level && instance->last_gap >= PPA_GAP_SLOW_MIN && duration >= 350U && duration <= 700U) {
            instance->is_fast = false;
            instance->decode_data = 0;
            instance->decode_count_bit = 0;
            instance->step = PpaStepSaveLow;
        } else if(
            level && instance->last_gap < PPA_GAP_SLOW_MIN && instance->slow_repeats > 0 &&
            duration >= 150U && duration < 350U) {
            instance->is_fast = true;
            instance->decode_data = 0;
            instance->decode_count_bit = 0;
            instance->step = PpaStepSaveLow;
        } else {
            instance->step = PpaStepReset;
        }
        break;

    case PpaStepSaveLow:
        if(!level && instance->decode_count_bit < PPA_FRAME_BITS) {
            instance->te_last = duration;
            instance->step = PpaStepCheckHigh;
        } else {
            instance->step = PpaStepReset;
        }
        break;

    case PpaStepCheckHigh: {
        if(!level) {
            instance->step = PpaStepReset;
            break;
        }
        const uint32_t te = instance->is_fast ? PPA_TE_FAST : PPA_TE_SLOW;
        const uint32_t period_delta = instance->is_fast ? 130U : 220U;
        const uint32_t short_delta = instance->is_fast ? 120U : 200U;
        const uint32_t long_delta = instance->is_fast ? 130U : 220U;
        const uint32_t low = instance->te_last;
        int bit = -1;
        if(ppa_absdiff(low + duration, te * 3U) >= period_delta) {
            bit = -1;
        } else if(ppa_absdiff(low, te) < short_delta && ppa_absdiff(duration, te * 2U) < long_delta) {
            bit = 0;
        } else if(ppa_absdiff(low, te * 2U) < long_delta && ppa_absdiff(duration, te) < short_delta) {
            bit = 1;
        }
        if(bit < 0) {
            instance->step = PpaStepReset;
        } else {
            instance->decode_data = (instance->decode_data << 1) | (uint64_t)bit;
            instance->decode_count_bit++;
            instance->decoder.decode_count_bit = instance->decode_count_bit;
            instance->step = PpaStepSaveLow;
        }
        break;
    }

    default:
        instance->step = PpaStepReset;
        break;
    }

    instance->te_last = duration;
    instance->decoder.te_last = duration;
}

uint8_t subghz_protocol_decoder_ppa_get_hash_data(void* context) {
    furi_check(context);
    SubGhzProtocolDecoderPpa* instance = context;
    uint64_t mix = instance->generic.data;
    return (uint8_t)(mix ^ (mix >> 8) ^ (mix >> 16) ^ (mix >> 24) ^ (mix >> 32) ^ (mix >> 40) ^
                     (mix >> 48) ^ (mix >> 56));
}

SubGhzProtocolStatus subghz_protocol_decoder_ppa_serialize(
    void* context,
    FlipperFormat* flipper_format,
    SubGhzRadioPreset* preset) {
    furi_check(context);
    SubGhzProtocolDecoderPpa* instance = context;
    return subghz_block_generic_serialize(&instance->generic, flipper_format, preset);
}

SubGhzProtocolStatus
    subghz_protocol_decoder_ppa_deserialize(void* context, FlipperFormat* flipper_format) {
    furi_check(context);
    SubGhzProtocolDecoderPpa* instance = context;
    SubGhzProtocolStatus ret = subghz_block_generic_deserialize(&instance->generic, flipper_format);
    if(ret == SubGhzProtocolStatusOk) {
        if(instance->generic.data_count_bit == PPA_STATIC_BITS ||
           instance->generic.data_count_bit == PPA_ROLLING_BITS) {
            ppa_parse_fields(&instance->generic);
        } else {
            ret = SubGhzProtocolStatusErrorValueBitCount;
        }
    }
    return ret;
}

void subghz_protocol_decoder_ppa_get_string(void* context, FuriString* output) {
    furi_check(context);
    SubGhzProtocolDecoderPpa* instance = context;
    ppa_parse_fields(&instance->generic);

    const bool is_rolling = instance->generic.data_count_bit == PPA_ROLLING_BITS;

    subghz_block_generic_global.btn_is_available = true;
    subghz_block_generic_global.cnt_is_available = is_rolling;
    subghz_block_generic_global.btn_length_bit = 2;
    subghz_block_generic_global.cnt_length_bit = PPA_CNT_BITS;
    subghz_block_generic_global.current_btn = instance->generic.btn;
    subghz_block_generic_global.current_cnt = instance->generic.cnt;
    if(!subghz_custom_btn_has_original()) {
        subghz_custom_btn_set_original(instance->generic.btn);
    }
    subghz_custom_btn_set_max(4);

    /* Preview the pressed D-pad button so the Btn line tracks the 2-bit code the encoder
     * would send: Up=0 Btn1, Down=1 Btn2, Left=2 Btn3, Right=3 Btn4. */
    uint8_t display_btn = instance->generic.btn;
    switch(subghz_custom_btn_get()) {
    case SUBGHZ_CUSTOM_BTN_UP:
        display_btn = 0;
        break;
    case SUBGHZ_CUSTOM_BTN_DOWN:
        display_btn = 1;
        break;
    case SUBGHZ_CUSTOM_BTN_LEFT:
        display_btn = 2;
        break;
    case SUBGHZ_CUSTOM_BTN_RIGHT:
        display_btn = 3;
        break;
    default:
        break;
    }

    if(is_rolling) {
        furi_string_cat_printf(
            output,
            "%s %dbit\r\n"
            "Sn:%06lX Btn:%s\r\n"
            "Cnt:%03lX",
            instance->generic.protocol_name,
            PPA_ROLLING_BITS,
            (unsigned long)instance->generic.serial,
            ppa_btn_name(display_btn),
            (unsigned long)instance->generic.cnt);
    } else {
        furi_string_cat_printf(
            output,
            "%s %dbit\r\n"
            "Sn:%06lX Btn:%s\r\n"
            "Static",
            instance->generic.protocol_name,
            PPA_STATIC_BITS,
            (unsigned long)instance->generic.serial,
            ppa_btn_name(display_btn));
    }
}

// --- encoder ---
// append_frame: the gap, the pilot, then the 28 bits MSB first (ppa.rs:212-220).
static size_t
    ppa_push_frame(LevelDuration* up, size_t index, size_t cap, uint32_t word, uint32_t te, uint32_t gap) {
    if(index + 2U + 2U * PPA_FRAME_BITS > cap) return index;
    up[index++] = level_duration_make(false, gap);
    up[index++] = level_duration_make(true, te);
    for(int8_t bit = PPA_FRAME_BITS - 1; bit >= 0; bit--) {
        if((word >> (uint8_t)bit) & 1U) {
            up[index++] = level_duration_make(false, 2U * te);
            up[index++] = level_duration_make(true, te);
        } else {
            up[index++] = level_duration_make(false, te);
            up[index++] = level_duration_make(true, 2U * te);
        }
    }
    return index;
}

static uint8_t ppa_select_button(uint8_t captured) {
    uint8_t code = captured;
    switch(subghz_custom_btn_get()) {
    case SUBGHZ_CUSTOM_BTN_OK:
        code = captured;
        break;
    case SUBGHZ_CUSTOM_BTN_UP:
        code = 0;
        break;
    case SUBGHZ_CUSTOM_BTN_DOWN:
        code = 1;
        break;
    case SUBGHZ_CUSTOM_BTN_LEFT:
        code = 2;
        break;
    case SUBGHZ_CUSTOM_BTN_RIGHT:
        code = 3;
        break;
    default:
        code = captured;
        break;
    }
    subghz_block_generic_global_button_override_get(&code);
    return code & PPA_BTN_MASK;
}

static bool ppa_get_upload(SubGhzProtocolEncoderPpa* instance) {
    LevelDuration* up = instance->encoder.upload;
    const size_t cap = PPA_UPLOAD_CAPACITY;
    size_t index = 0;

    uint32_t serial = 0, origin = 0;
    uint8_t btn = 0;
    bool is_rolling = false;
    uint16_t cnt = 0;
    if(!ppa_fields(
           instance->generic.data,
           instance->generic.data_count_bit,
           &serial,
           &btn,
           &is_rolling,
           &cnt,
           &origin)) {
        return false;
    }

    if(!subghz_custom_btn_has_original()) {
        subghz_custom_btn_set_original(btn);
    }
    subghz_custom_btn_set_max(4);
    btn = ppa_select_button(btn);
    instance->generic.btn = btn;

    if(!is_rolling) {
        const uint32_t slow = ppa_pack_slow(serial, btn);
        instance->generic.data = (uint64_t)slow;
        instance->generic.data_count_bit = PPA_STATIC_BITS;
        for(uint8_t r = 0; r < PPA_STATIC_REPEATS; r++) {
            index = ppa_push_frame(up, index, cap, slow, PPA_TE_SLOW, PPA_GAP_SLOW);
        }
    } else {
        // Counter + 1, wrapping 0x7FF -> 0 (ppa.rs:438). An explicit override names the next cnt.
        uint16_t next = (uint16_t)((cnt + 1U > PPA_CNT_MASK) ? 0U : (cnt + 1U));
        uint32_t next32 = next;
        subghz_block_generic_global_counter_override_get(&next32);
        next = (uint16_t)(next32 & PPA_CNT_MASK);

        const uint32_t payload = (origin ^ ppa_linear_mask(next)) & PPA_PAYLOAD_MASK;
        const uint64_t data = ppa_pack_rolling(serial, btn, payload);
        instance->generic.data = data;
        instance->generic.data_count_bit = PPA_ROLLING_BITS;
        instance->generic.cnt = next;

        const uint32_t slow = (uint32_t)(data >> PPA_FRAME_BITS) & PPA_WORD_MASK;
        const uint32_t fast = (uint32_t)data & PPA_WORD_MASK;
        for(uint8_t r = 0; r < PPA_SLOW_REPEATS; r++) {
            index = ppa_push_frame(up, index, cap, slow, PPA_TE_SLOW, PPA_GAP_SLOW);
        }
        for(uint8_t r = 0; r < PPA_FAST_REPEATS; r++) {
            index = ppa_push_frame(up, index, cap, fast, PPA_TE_FAST, PPA_GAP_FAST);
        }
    }

    instance->encoder.size_upload = index;
    return index > 0 && index <= cap;
}

void* subghz_protocol_encoder_ppa_alloc(SubGhzEnvironment* environment) {
    UNUSED(environment);
    SubGhzProtocolEncoderPpa* instance = malloc(sizeof(SubGhzProtocolEncoderPpa));
    memset(instance, 0, sizeof(SubGhzProtocolEncoderPpa));
    instance->base.protocol = &subghz_protocol_ppa;
    instance->generic.protocol_name = instance->base.protocol->name;
    instance->encoder.repeat = PPA_REPEAT_DEFAULT;
    instance->encoder.size_upload = PPA_UPLOAD_CAPACITY;
    instance->encoder.upload = malloc(instance->encoder.size_upload * sizeof(LevelDuration));
    instance->encoder.is_running = false;
    return instance;
}

void subghz_protocol_encoder_ppa_free(void* context) {
    furi_check(context);
    SubGhzProtocolEncoderPpa* instance = context;
    free(instance->encoder.upload);
    free(instance);
}

SubGhzProtocolStatus
    subghz_protocol_encoder_ppa_deserialize(void* context, FlipperFormat* flipper_format) {
    furi_check(context);
    SubGhzProtocolEncoderPpa* instance = context;
    SubGhzProtocolStatus ret = subghz_block_generic_deserialize(&instance->generic, flipper_format);
    if(ret != SubGhzProtocolStatusOk) return ret;
    if(instance->generic.data_count_bit != PPA_STATIC_BITS &&
       instance->generic.data_count_bit != PPA_ROLLING_BITS) {
        return SubGhzProtocolStatusErrorValueBitCount;
    }
    ppa_parse_fields(&instance->generic);
    if(!subghz_custom_btn_has_original()) {
        subghz_custom_btn_set_original(instance->generic.btn);
    }
    subghz_custom_btn_set_max(4);
    flipper_format_read_uint32(flipper_format, "Repeat", (uint32_t*)&instance->encoder.repeat, 1);
    instance->encoder.front = 0;
    if(!ppa_get_upload(instance)) return SubGhzProtocolStatusErrorEncoderGetUpload;
    instance->encoder.is_running = true;
    return SubGhzProtocolStatusOk;
}

void subghz_protocol_encoder_ppa_stop(void* context) {
    SubGhzProtocolEncoderPpa* instance = context;
    instance->encoder.is_running = false;
    instance->encoder.front = 0;
}

LevelDuration subghz_protocol_encoder_ppa_yield(void* context) {
    SubGhzProtocolEncoderPpa* instance = context;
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
