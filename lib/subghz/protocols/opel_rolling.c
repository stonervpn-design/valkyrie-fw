/*
 * Opel Rolling: old two-button Opel lock/unlock remote (board "28 5442 01"),
 * decode and transmit. Native C port for Valkyrie firmware.
 *
 * Ported from KAT (KaraZajac/KAT) src/protocols/opel_rolling.rs.
 * KAT is BSD-3-Clause licensed. Protocol decoder is KAT's own work,
 * attributed to .kara (KAT author). This is an authorized port.
 *
 * Air format / framing / bit order / check / rolling law are translated
 * faithfully from opel_rolling.rs. Line citations throughout refer to that file.
 *
 * rs lines 9-13: the bit is the length of a whole period, in units of 150 us.
 *   A 0 is two units pause + two carrier (600 us), a 1 is three + three (900 us).
 *   A press is the frame three times. First copy has 57 periods of 600 us in
 *   front (carrier first), the others four. Each copy starts with a sync:
 *   two units carrier, four pause, four carrier.
 * rs lines 15-28: 60-bit (15-nibble) frame layout.
 */

#include "opel_rolling.h"

#include "../blocks/decoder.h"
#include "../blocks/encoder.h"
#include "../blocks/generic.h"

#include "../blocks/custom_btn_i.h"

#include <string.h>

// rs line 69: UNIT = 150. rs line 70: TOL = 60.
#define OPEL_UNIT_US          150U
#define OPEL_TOL_US           60U
// rs line 71-72: frame / held frame bit counts.
#define OPEL_FRAME_BITS       60U
#define OPEL_HELD_BITS        32U
// rs lines 74-75: leading 600 us periods before the first copy and the others.
#define OPEL_LEAD_FIRST       57U
#define OPEL_LEAD_NEXT        4U
// rs line 77: carriers of two units KAT wants before the sync's pause.
#define OPEL_LEAD_MIN         2U
// rs line 78: a press is the frame three times.
#define OPEL_COPIES           3U
// rs line 80: pause between copies (823..1688 us in the recordings).
#define OPEL_COPY_GAP_US      1200U
// rs line 196: trailing pause after the last copy.
#define OPEL_END_GAP_US       10000U
// rs lines 81-83: button nibbles.
#define OPEL_UNLOCK           0xAU
#define OPEL_LOCK             0xBU
#define OPEL_HELD             0x9U
// 12-bit counter (rs line 143).
#define OPEL_CNT_MASK         0xFFFU
#define OPEL_CNT_BITS         12U

#define OPEL_UPLOAD_CAPACITY  1024U
#define OPEL_REPEAT_DEFAULT   1

// rs line 86: FLAGS[r] = which of the six plain nibbles are inverted (bit 5 = first).
static const uint8_t opel_flags[16] = {
    0x15, 0x16, 0x19, 0x1A, 0x25, 0x26, 0x29, 0x2A,
    0x23, 0x2D, 0x27, 0x24, 0x3C, 0x1D, 0x1E, 0x35};

typedef enum {
    OpelStepLead = 0, // rs line 203: counting 600 us periods (carriers seen so far)
    OpelStepSyncHigh, // rs line 205: the sync's four units of carrier
    OpelStepLow,      // rs line 207: a period's pause
    OpelStepHigh,     // rs line 209: a period's carrier
} OpelDecoderStep;

struct SubGhzProtocolDecoderOpelRolling {
    SubGhzProtocolDecoderBase base;

    SubGhzBlockDecoder decoder;
    SubGhzBlockGeneric generic;

    OpelDecoderStep step;
    uint64_t frame;
    uint16_t count;
    uint8_t lead_highs;
    bool high_long; // whether the pause before this carrier was a long (1) one
};

struct SubGhzProtocolEncoderOpelRolling {
    SubGhzProtocolEncoderBase base;

    SubGhzProtocolBlockEncoder encoder;
    SubGhzBlockGeneric generic;
};

// ---- function table ------------------------------------------------------

const SubGhzProtocolDecoder subghz_protocol_opel_rolling_decoder = {
    .alloc = subghz_protocol_decoder_opel_rolling_alloc,
    .free = subghz_protocol_decoder_opel_rolling_free,
    .feed = subghz_protocol_decoder_opel_rolling_feed,
    .reset = subghz_protocol_decoder_opel_rolling_reset,
    .get_hash_data = subghz_protocol_decoder_opel_rolling_get_hash_data,
    .serialize = subghz_protocol_decoder_opel_rolling_serialize,
    .deserialize = subghz_protocol_decoder_opel_rolling_deserialize,
    .get_string = subghz_protocol_decoder_opel_rolling_get_string,
};

const SubGhzProtocolEncoder subghz_protocol_opel_rolling_encoder = {
    .alloc = subghz_protocol_encoder_opel_rolling_alloc,
    .free = subghz_protocol_encoder_opel_rolling_free,
    .deserialize = subghz_protocol_encoder_opel_rolling_deserialize,
    .stop = subghz_protocol_encoder_opel_rolling_stop,
    .yield = subghz_protocol_encoder_opel_rolling_yield,
};

const SubGhzProtocol subghz_protocol_opel_rolling = {
    .name = SUBGHZ_PROTOCOL_OPEL_ROLLING_NAME,
    .type = SubGhzProtocolTypeDynamic,
    // rs lines 57-59: PWM / AM, rolling code. Decodable|Load|Save|Send.
    .flag = SubGhzProtocolFlag_433 | SubGhzProtocolFlag_AM | SubGhzProtocolFlag_Decodable |
            SubGhzProtocolFlag_Load | SubGhzProtocolFlag_Save | SubGhzProtocolFlag_Send,
    .decoder = &subghz_protocol_opel_rolling_decoder,
    .encoder = &subghz_protocol_opel_rolling_encoder,
};

// ---- frame maths (rs lines 97-137) ---------------------------------------

// rs lines 97-100: the check over `nibbles` nibbles of `value` (highest first),
// before the last inversion: start 0; rotate acc left by one bit (4-bit field),
// XOR the nibble in.
static uint8_t opel_check(uint64_t value, uint8_t nibbles) {
    uint8_t acc = 0;
    for(int i = (int)nibbles - 1; i >= 0; i--) {
        acc = (uint8_t)((((acc << 1) | (acc >> 3)) & 0xF) ^ (uint8_t)((value >> (4 * i)) & 0xF));
    }
    return acc;
}

typedef struct {
    uint8_t button; // nibble 0
    uint32_t serial; // 24 bits
    uint32_t plain; // 24 bits (three nibbles + 12-bit counter)
    uint8_t r; // 4 bits
} OpelFields;

// rs lines 112-125: parse 60 frame bits whose check nibble is right.
static bool opel_fields_parse(uint64_t frame, OpelFields* out) {
    if(((opel_check(frame >> 4, 14) ^ 0xF) & 0xF) != (uint8_t)(frame & 0xF)) {
        return false;
    }
    uint8_t r = (uint8_t)((~(frame >> 4)) & 0xF);
    uint32_t plain = 0;
    for(uint8_t i = 0; i < 6; i++) {
        uint8_t n = (uint8_t)((frame >> (28 - 4 * i)) & 0xF);
        uint8_t v = ((opel_flags[r] >> (5 - i)) & 1) ? (uint8_t)(n ^ 0xF) : n;
        plain = (plain << 4) | (uint32_t)((uint8_t)(v - r) & 0xF);
    }
    out->button = (uint8_t)((frame >> 56) & 0xF);
    out->serial = (uint32_t)((frame >> 32) & 0xFFFFFFUL);
    out->plain = plain;
    out->r = r;
    return true;
}

// rs lines 127-137: build the 60 frame bits.
static uint64_t opel_fields_frame(const OpelFields* f) {
    uint64_t frame = ((uint64_t)(f->button & 0xF) << 24) | (uint64_t)(f->serial & 0xFFFFFFUL);
    for(uint8_t i = 0; i < 6; i++) {
        uint8_t v = (uint8_t)((((f->plain >> (20 - 4 * i)) & 0xF) + f->r) & 0xF);
        uint8_t n = ((opel_flags[f->r & 0xF] >> (5 - i)) & 1) ? (uint8_t)(v ^ 0xF) : v;
        frame = (frame << 4) | (uint64_t)n;
    }
    frame = (frame << 4) | (uint64_t)((~f->r) & 0xF);
    frame = (frame << 4) | (uint64_t)((opel_check(frame, 14) ^ 0xF) & 0xF);
    return frame;
}

// rs lines 166-178: decode a held frame's 32 bits (nibble 9, serial, check).
static bool opel_held_valid(uint64_t frame, uint32_t* serial_out) {
    if((uint8_t)((frame >> 28) & 0xF) != OPEL_HELD) return false;
    if((opel_check(frame >> 4, 7) & 0xF) != (uint8_t)(frame & 0xF)) return false;
    *serial_out = (uint32_t)((frame >> 4) & 0xFFFFFFUL);
    return true;
}

// ---- generic <-> fields glue --------------------------------------------
// Flipper generic storage:
//   generic.data          = 60-bit (or 32-bit held) frame
//   generic.serial        = 24-bit serial
//   generic.btn           = button nibble (0xA Unlock / 0xB Lock / 0x9 Held)
//   generic.cnt           = 12-bit counter (rs line 143)
//   generic.extra         = 24-bit plain value (rs line 46)
//   generic.data_3        = r (rs: nibble the remote picks anew per press)
//   generic.data_count_bit= 60 (press) or 32 (held)

static void opel_parse_fields(SubGhzBlockGeneric* g) {
    if(g->data_count_bit == OPEL_HELD_BITS) {
        uint32_t serial = 0;
        opel_held_valid(g->data, &serial);
        g->serial = serial;
        g->btn = OPEL_HELD;
        g->cnt = 0;
        g->extra = 0;
        g->data_3 = 0;
        g->te = OPEL_UNIT_US;
        return;
    }
    OpelFields f;
    if(opel_fields_parse(g->data, &f)) {
        g->serial = f.serial;
        g->btn = f.button;
        g->cnt = (uint32_t)(f.plain & OPEL_CNT_MASK); // rs line 143
        g->extra = (uint32_t)f.plain; // rs line 148
        g->data_3 = f.r;
    }
    g->te = OPEL_UNIT_US;
    g->data_count_bit = OPEL_FRAME_BITS;
}

// Rebuild generic.data (the 60-bit frame) from the stored fields.
static void opel_rebuild(SubGhzBlockGeneric* g) {
    OpelFields f;
    f.button = (uint8_t)(g->btn & 0xF);
    f.serial = (uint32_t)(g->serial & 0xFFFFFFUL);
    // plain = three plain nibbles kept, 12-bit counter from cnt (rs line 160).
    f.plain = (uint32_t)((g->extra & 0xFFF000UL) | (g->cnt & OPEL_CNT_MASK));
    f.r = (uint8_t)(g->data_3 & 0xF);
    g->extra = f.plain;
    g->data = opel_fields_frame(&f);
    g->data_count_bit = OPEL_FRAME_BITS;
    g->te = OPEL_UNIT_US;
}

// Map a pressed D-pad direction to the Opel button nibble for the on-screen preview.
// Mirrors the encoder's bit map: Up = Unlock (0xA), Down = Lock (0xB); else keep captured.
static uint8_t opel_ui_button(uint8_t custom, uint8_t original_btn) {
    switch(custom) {
    case SUBGHZ_CUSTOM_BTN_UP:
        return OPEL_UNLOCK;
    case SUBGHZ_CUSTOM_BTN_DOWN:
        return OPEL_LOCK;
    case SUBGHZ_CUSTOM_BTN_OK:
    default:
        return original_btn;
    }
}

static const char* opel_btn_name(uint8_t btn) {
    // rs lines 88-95.
    switch(btn) {
    case OPEL_UNLOCK:
        return "Unlock";
    case OPEL_LOCK:
        return "Lock";
    case OPEL_HELD:
        return "Held";
    default:
        return "Unknown";
    }
}

// ---- encoder -------------------------------------------------------------

// rs lines 180-199: pulses of a press = the frame COPIES times and a pause.
static size_t opel_get_upload_pulses(LevelDuration* up, size_t cap, uint64_t frame) {
    size_t i = 0;
    const uint32_t u2 = 2 * OPEL_UNIT_US;
    const uint32_t u4 = 4 * OPEL_UNIT_US;

    for(uint8_t copy = 0; copy < OPEL_COPIES; copy++) {
        uint8_t lead = (copy == 0) ? OPEL_LEAD_FIRST : OPEL_LEAD_NEXT;
        for(uint8_t n = 0; n < lead; n++) {
            if(i < cap) up[i++] = level_duration_make(true, u2);
            if(i < cap) up[i++] = level_duration_make(false, u2);
        }
        // sync: two units carrier, four pause, four carrier (rs lines 188-190)
        if(i < cap) up[i++] = level_duration_make(true, u2);
        if(i < cap) up[i++] = level_duration_make(false, u4);
        if(i < cap) up[i++] = level_duration_make(true, u4);
        // 60 bits, MSB first; each bit: pause half then carrier half (rs 191-195)
        for(int b = (int)OPEL_FRAME_BITS - 1; b >= 0; b--) {
            uint32_t half = ((frame >> b) & 1) ? (3 * OPEL_UNIT_US) : (2 * OPEL_UNIT_US);
            if(i < cap) up[i++] = level_duration_make(false, half);
            if(i < cap) up[i++] = level_duration_make(true, half);
        }
        uint32_t gap = ((unsigned)(copy + 1) < OPEL_COPIES) ? OPEL_COPY_GAP_US : OPEL_END_GAP_US;
        if(i < cap) up[i++] = level_duration_make(false, gap);
    }
    return i;
}

// Two-button D-pad: Up = Unlock (bit 1), Down = Lock (bit 0). Valkyrie map_get
// is a no-op, so read the pressed id directly.
static uint8_t opel_get_btn_bit(void) {
    switch(subghz_custom_btn_get()) {
    case SUBGHZ_CUSTOM_BTN_UP:
        return 1U; // Unlock
    case SUBGHZ_CUSTOM_BTN_DOWN:
        return 0U; // Lock
    default:
        return subghz_custom_btn_get_original() & 1U;
    }
}

static bool opel_get_upload(SubGhzProtocolEncoderOpelRolling* instance) {
    SubGhzBlockGeneric* g = &instance->generic;

    // Button: bit 1 -> Unlock (0xA), bit 0 -> Lock (0xB).
    uint8_t btn_bit = (g->btn == OPEL_UNLOCK) ? 1U : 0U;
    if(!subghz_custom_btn_has_original()) {
        subghz_custom_btn_set_original(btn_bit);
        subghz_custom_btn_set_max(2);
    }
    btn_bit = opel_get_btn_bit();
    g->btn = btn_bit ? OPEL_UNLOCK : OPEL_LOCK;

    // Counter is in the clear (rs lines 27-28, 46): roll to the next press.
    // Honor a user counter override; otherwise increment (rs lines 154-162).
    if(!subghz_block_generic_global_counter_override_get(&g->cnt)) {
        g->cnt = (g->cnt + 1) & OPEL_CNT_MASK;
    } else {
        g->cnt &= OPEL_CNT_MASK;
    }
    // r is picked anew per press: +1 (rs line 161).
    g->data_3 = (uint8_t)((g->data_3 + 1) & 0xF);

    opel_rebuild(g);

    size_t index = opel_get_upload_pulses(instance->encoder.upload, OPEL_UPLOAD_CAPACITY, g->data);
    instance->encoder.size_upload = index;
    return index > 0 && index <= OPEL_UPLOAD_CAPACITY;
}

void* subghz_protocol_encoder_opel_rolling_alloc(SubGhzEnvironment* environment) {
    UNUSED(environment);
    SubGhzProtocolEncoderOpelRolling* instance = malloc(sizeof(SubGhzProtocolEncoderOpelRolling));
    memset(instance, 0, sizeof(SubGhzProtocolEncoderOpelRolling));
    instance->base.protocol = &subghz_protocol_opel_rolling;
    instance->generic.protocol_name = instance->base.protocol->name;
    instance->encoder.repeat = OPEL_REPEAT_DEFAULT;
    instance->encoder.size_upload = OPEL_UPLOAD_CAPACITY;
    instance->encoder.upload = malloc(OPEL_UPLOAD_CAPACITY * sizeof(LevelDuration));
    instance->encoder.is_running = false;
    return instance;
}

void subghz_protocol_encoder_opel_rolling_free(void* context) {
    furi_check(context);
    SubGhzProtocolEncoderOpelRolling* instance = context;
    free(instance->encoder.upload);
    free(instance);
}

SubGhzProtocolStatus
    subghz_protocol_encoder_opel_rolling_deserialize(void* context, FlipperFormat* flipper_format) {
    furi_check(context);
    SubGhzProtocolEncoderOpelRolling* instance = context;
    SubGhzProtocolStatus ret = subghz_block_generic_deserialize(&instance->generic, flipper_format);
    if(ret != SubGhzProtocolStatusOk) return ret;
    // rs lines 314-319: only a full 60-bit press frame can be re-sent (not held).
    if(instance->generic.data_count_bit != OPEL_FRAME_BITS) {
        return SubGhzProtocolStatusErrorValueBitCount;
    }
    opel_parse_fields(&instance->generic);
    if(!subghz_custom_btn_has_original()) {
        subghz_custom_btn_set_original((instance->generic.btn == OPEL_UNLOCK) ? 1U : 0U);
        subghz_custom_btn_set_max(2);
    }
    flipper_format_read_uint32(flipper_format, "Repeat", (uint32_t*)&instance->encoder.repeat, 1);
    instance->encoder.front = 0;
    if(!opel_get_upload(instance)) return SubGhzProtocolStatusErrorEncoderGetUpload;
    instance->encoder.is_running = true;
    return SubGhzProtocolStatusOk;
}

void subghz_protocol_encoder_opel_rolling_stop(void* context) {
    SubGhzProtocolEncoderOpelRolling* instance = context;
    instance->encoder.is_running = false;
    instance->encoder.front = 0;
}

LevelDuration subghz_protocol_encoder_opel_rolling_yield(void* context) {
    SubGhzProtocolEncoderOpelRolling* instance = context;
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

// ---- decoder -------------------------------------------------------------

static void opel_reset_soft(SubGhzProtocolDecoderOpelRolling* instance) {
    instance->step = OpelStepLead;
    instance->frame = 0;
    instance->count = 0;
    instance->lead_highs = 0;
    instance->high_long = false;
    instance->decoder.decode_data = 0;
    instance->decoder.decode_count_bit = 0;
}

void* subghz_protocol_decoder_opel_rolling_alloc(SubGhzEnvironment* environment) {
    UNUSED(environment);
    SubGhzProtocolDecoderOpelRolling* instance = malloc(sizeof(SubGhzProtocolDecoderOpelRolling));
    memset(instance, 0, sizeof(SubGhzProtocolDecoderOpelRolling));
    instance->base.protocol = &subghz_protocol_opel_rolling;
    instance->generic.protocol_name = instance->base.protocol->name;
    opel_reset_soft(instance);
    return instance;
}

void subghz_protocol_decoder_opel_rolling_free(void* context) {
    furi_check(context);
    free(context);
}

void subghz_protocol_decoder_opel_rolling_reset(void* context) {
    furi_check(context);
    opel_reset_soft(context);
}

// rs lines 220-222: abs_diff(duration, units*UNIT) <= TOL.
static bool opel_is_units(uint32_t duration, uint32_t units) {
    uint32_t target = units * OPEL_UNIT_US;
    uint32_t diff = (duration > target) ? (duration - target) : (target - duration);
    return diff <= OPEL_TOL_US;
}

// rs lines 229-232: a pulse that fits nowhere -> start over, with this pulse as
// the first carrier when it is one.
static void opel_restart(SubGhzProtocolDecoderOpelRolling* instance, bool level, uint32_t duration) {
    instance->step = OpelStepLead;
    instance->frame = 0;
    instance->count = 0;
    instance->high_long = false;
    instance->lead_highs = (level && opel_is_units(duration, 2)) ? 1 : 0;
}

// Emit the held frame (rs lines 235-237): valid only in Low after 32 bits.
static void opel_emit_held(SubGhzProtocolDecoderOpelRolling* instance) {
    uint32_t serial = 0;
    if(instance->count == OPEL_HELD_BITS && opel_held_valid(instance->frame, &serial)) {
        instance->generic.data = instance->frame;
        instance->generic.data_count_bit = OPEL_HELD_BITS;
        opel_parse_fields(&instance->generic);
        if(instance->base.callback) {
            instance->base.callback(&instance->base, instance->base.context);
        }
    }
}

// Emit a full 60-bit press frame if its check nibble fits (rs lines 295-298).
static void opel_emit_press(SubGhzProtocolDecoderOpelRolling* instance) {
    OpelFields f;
    if(opel_fields_parse(instance->frame, &f)) {
        instance->generic.data = instance->frame;
        instance->generic.data_count_bit = OPEL_FRAME_BITS;
        opel_parse_fields(&instance->generic);
        if(!subghz_custom_btn_has_original()) {
            subghz_custom_btn_set_original((instance->generic.btn == OPEL_UNLOCK) ? 1U : 0U);
            subghz_custom_btn_set_max(2);
        }
        if(instance->base.callback) {
            instance->base.callback(&instance->base, instance->base.context);
        }
    }
}

// rs lines 263-302: state machine over the pulses, one frame per sync.
void subghz_protocol_decoder_opel_rolling_feed(void* context, bool level, uint32_t duration) {
    furi_check(context);
    SubGhzProtocolDecoderOpelRolling* instance = context;

    switch(instance->step) {
    case OpelStepLead:
        // rs lines 265-270.
        if(level && opel_is_units(duration, 2)) {
            if(instance->lead_highs < 0xFF) instance->lead_highs++;
        } else if(!level && opel_is_units(duration, 2) && instance->lead_highs > 0) {
            // a 600 us pause between lead carriers: stay.
        } else if(
            !level && !opel_is_units(duration, 2) && instance->lead_highs >= OPEL_LEAD_MIN &&
            opel_is_units(duration, 4)) {
            instance->step = OpelStepSyncHigh;
        } else {
            opel_restart(instance, level, duration);
        }
        break;

    case OpelStepSyncHigh:
        // rs lines 271-277.
        if(level && opel_is_units(duration, 4)) {
            instance->step = OpelStepLow;
            instance->frame = 0;
            instance->count = 0;
        } else {
            opel_restart(instance, level, duration);
        }
        break;

    case OpelStepLow:
        // rs lines 278-286.
        if(!level && (opel_is_units(duration, 2) || opel_is_units(duration, 3))) {
            instance->step = OpelStepHigh;
            instance->high_long = opel_is_units(duration, 3);
        } else {
            opel_emit_held(instance);
            opel_restart(instance, level, duration);
        }
        break;

    case OpelStepHigh:
        // rs lines 287-299.
        if(!level || !opel_is_units(duration, instance->high_long ? 3 : 2)) {
            opel_restart(instance, level, duration);
            break;
        }
        instance->frame = (instance->frame << 1) | (uint64_t)(instance->high_long ? 1U : 0U);
        instance->count++;
        instance->decoder.decode_count_bit = instance->count;
        instance->step = OpelStepLow;
        if(instance->count == OPEL_FRAME_BITS) {
            opel_emit_press(instance);
            instance->step = OpelStepLead;
            instance->frame = 0;
            instance->count = 0;
            instance->lead_highs = 0;
            instance->high_long = false;
        }
        break;

    default:
        opel_reset_soft(instance);
        break;
    }

    instance->decoder.te_last = duration;
}

uint8_t subghz_protocol_decoder_opel_rolling_get_hash_data(void* context) {
    furi_check(context);
    SubGhzProtocolDecoderOpelRolling* instance = context;
    uint64_t mix = instance->generic.data;
    return (uint8_t)(mix ^ (mix >> 8) ^ (mix >> 16) ^ (mix >> 24) ^ (mix >> 32) ^ (mix >> 40) ^
                     (mix >> 48) ^ (mix >> 56));
}

SubGhzProtocolStatus subghz_protocol_decoder_opel_rolling_serialize(
    void* context,
    FlipperFormat* flipper_format,
    SubGhzRadioPreset* preset) {
    furi_check(context);
    SubGhzProtocolDecoderOpelRolling* instance = context;
    return subghz_block_generic_serialize(&instance->generic, flipper_format, preset);
}

SubGhzProtocolStatus
    subghz_protocol_decoder_opel_rolling_deserialize(void* context, FlipperFormat* flipper_format) {
    furi_check(context);
    SubGhzProtocolDecoderOpelRolling* instance = context;
    SubGhzProtocolStatus ret = subghz_block_generic_deserialize(&instance->generic, flipper_format);
    if(ret == SubGhzProtocolStatusOk) {
        if(instance->generic.data_count_bit == OPEL_FRAME_BITS ||
           instance->generic.data_count_bit == OPEL_HELD_BITS) {
            opel_parse_fields(&instance->generic);
        } else {
            ret = SubGhzProtocolStatusErrorValueBitCount;
        }
    }
    return ret;
}

void subghz_protocol_decoder_opel_rolling_get_string(void* context, FuriString* output) {
    furi_check(context);
    SubGhzProtocolDecoderOpelRolling* instance = context;
    opel_parse_fields(&instance->generic);

    if(instance->generic.data_count_bit == OPEL_HELD_BITS) {
        // rs lines 30-32: held frame carries no counter.
        furi_string_cat_printf(
            output,
            "%s 32bit\r\n"
            "Sn:%06lX\r\n"
            "Btn:%s",
            instance->generic.protocol_name,
            (unsigned long)instance->generic.serial,
            opel_btn_name(instance->generic.btn));
        return;
    }

    subghz_block_generic_global.btn_is_available = true;
    subghz_block_generic_global.cnt_is_available = true;
    subghz_block_generic_global.btn_length_bit = 4;
    subghz_block_generic_global.cnt_length_bit = OPEL_CNT_BITS;
    subghz_block_generic_global.current_btn = instance->generic.btn;
    subghz_block_generic_global.current_cnt = instance->generic.cnt;
    if(!subghz_custom_btn_has_original()) {
        subghz_custom_btn_set_original((instance->generic.btn == OPEL_UNLOCK) ? 1U : 0U);
    }
    subghz_custom_btn_set_max(2);

    // Preview the pressed D-pad button so the Btn line tracks Up=Unlock/Down=Lock.
    uint8_t display_btn = instance->generic.btn;
    uint8_t custom_btn_id = subghz_custom_btn_get();
    if(custom_btn_id != SUBGHZ_CUSTOM_BTN_OK) {
        display_btn = opel_ui_button(custom_btn_id, instance->generic.btn);
    }

    furi_string_cat_printf(
        output,
        "%s 60bit\r\n"
        "Sn:%06lX\r\n"
        "Btn:%s Cnt:%03lX\r\n"
        "Plain:%06lX",
        instance->generic.protocol_name,
        (unsigned long)instance->generic.serial,
        opel_btn_name(display_btn),
        (unsigned long)instance->generic.cnt,
        (unsigned long)instance->generic.extra);
}
