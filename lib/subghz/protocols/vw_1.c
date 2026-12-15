/*
 * VW-1: oldest Volkswagen Group rolling-code remote (VW/Audi/Seat/Skoda, ~1998-2005).
 * Decode and transmit. There is no secret key and no checksum, only an obfuscation of the
 * 32-bit UID and a 24-bit LFSR whose state advances a fixed 23 ticks per press. This is the
 * "VW-1" of Garcia, Oswald, Kasper & Pavlides, "Lock It and Still Lose It" (USENIX Security
 * 2016, 3.2). A single capture yields the UID and the register's state; the next valid code
 * is the state advanced one step.
 *
 * Native C port for Valkyrie firmware of KAT's own VW-1 decoder.
 * Source: KaraZajac/KAT, src/protocols/vw_1.rs (BSD-3-Clause). Air format, timings, framing,
 * bit order, obfuscation mask and LFSR law all translated faithfully from that file; the
 * rust line numbers backing each piece are cited in the comments below.
 * Original author: .kara (KAT is BSD-3-Clause; attribution preserved per licence).
 *
 * Structural template: lib/subghz/protocols/mercedes_v1.c (decoder FSM, encoder get_upload/
 * yield, alloc/free, serialize/deserialize, get_string, SubGhzBlockGeneric, custom_btn_i,
 * the three registration structs).
 */

#include "vw_1.h"

#include "../blocks/decoder.h"
#include "../blocks/encoder.h"
#include "../blocks/generic.h"

#include "../blocks/custom_btn_i.h"

#include <string.h>

// --- air format, from vw_1.rs ---
// UNIT: one pulse-width unit, ~500 us (vw_1.rs:75). A 0 is 1 unit carrier + 2 units pause,
// a 1 is 2 units carrier + 1 unit pause, start is 3 units carrier + 3 units pause,
// stop is 2 units carrier then a long pause (vw_1.rs:17-21, 73-74, 195-204).
#define VW_1_UNIT_US    500U
#define VW_1_FRAME_BITS 60 // frame is 60 data bits sent LSB-first within each byte (vw_1.rs:18-19, 76)

// LFSR feedback x^24 + x^7 + x^2 + x + 1 (vw_1.rs:31-32, 77-78).
#define VW_1_POLY       0x1000087UL
#define VW_1_STATE_MASK 0xFFFFFFUL
// Ticks the register is clocked for each new press (vw_1.rs:33, 79-80).
#define VW_1_STEP_TICKS 23

// Button nibble: 1 = Unlock, 2 = Lock (vw_1.rs:29, 81-82).
#define VW_1_UNLOCK 1U
#define VW_1_LOCK   2U

// Copies per press and the pauses, from the recordings (vw_1.rs:20-21, 83-86).
#define VW_1_COPIES        3
#define VW_1_COPY_GAP_US   10000U
#define VW_1_END_GAP_US    100000U
// Pause that must close a frame to distinguish VW-1 from another 500/1000us PWM signal
// that runs straight on (vw_1.rs:42-44, 87-90).
#define VW_1_GAP_MIN_US    2500U

// TX repeats and upload capacity. One press is 2 + 2*60 + 2 edges = 124 per copy, 3 copies
// plus one trailing gap -> 373; round up generously.
#define VW_1_REPEAT_DEFAULT  3
#define VW_1_UPLOAD_CAPACITY 512

// Pulse-width window classifiers (vw_1.rs:208-216).
static bool vw_1_is_short(uint32_t d) {
    return (d >= 250U) && (d <= 750U); // vw_1.rs:208-210
}
static bool vw_1_is_long(uint32_t d) {
    return (d >= 751U) && (d <= 1250U); // vw_1.rs:211-213
}
static bool vw_1_is_start(uint32_t d) {
    return (d >= 1251U) && (d <= 2200U); // vw_1.rs:214-216
}

// Decoder FSM steps, mirroring the rust `Step` enum (vw_1.rs:218-232).
typedef enum {
    Vw1StepIdle = 0, // waiting for the start pulse's carrier
    Vw1StepStartLow, // start carrier seen; waiting for its pause
    Vw1StepBitHigh, // waiting for a data bit's carrier
    Vw1StepBitLowShort, // waiting for a data bit's pause; carrier before it was short (a 0)
    Vw1StepBitLowLong, // waiting for a data bit's pause; carrier before it was long (a 1)
    Vw1StepStop, // 60 bits in; waiting for the stop carrier
    Vw1StepGap, // stop carrier in; waiting for the closing pause
} Vw1Step;

struct SubGhzProtocolDecoderVw1 {
    SubGhzProtocolDecoderBase base;

    SubGhzBlockDecoder decoder;
    SubGhzBlockGeneric generic;

    Vw1Step step;
    uint64_t frame;
    uint8_t count;
};

struct SubGhzProtocolEncoderVw1 {
    SubGhzProtocolEncoderBase base;

    SubGhzProtocolBlockEncoder encoder;
    SubGhzBlockGeneric generic;
};

const SubGhzProtocolDecoder subghz_protocol_vw_1_decoder = {
    .alloc = subghz_protocol_decoder_vw_1_alloc,
    .free = subghz_protocol_decoder_vw_1_free,
    .feed = subghz_protocol_decoder_vw_1_feed,
    .reset = subghz_protocol_decoder_vw_1_reset,
    .get_hash_data = subghz_protocol_decoder_vw_1_get_hash_data,
    .serialize = subghz_protocol_decoder_vw_1_serialize,
    .deserialize = subghz_protocol_decoder_vw_1_deserialize,
    .get_string = subghz_protocol_decoder_vw_1_get_string,
};

const SubGhzProtocolEncoder subghz_protocol_vw_1_encoder = {
    .alloc = subghz_protocol_encoder_vw_1_alloc,
    .free = subghz_protocol_encoder_vw_1_free,
    .deserialize = subghz_protocol_encoder_vw_1_deserialize,
    .stop = subghz_protocol_encoder_vw_1_stop,
    .yield = subghz_protocol_encoder_vw_1_yield,
};

// rf: AM / OOK (Coding::Pwm, Rf::AM, preset AM650) (vw_1.rs:58-70).
const SubGhzProtocol subghz_protocol_vw_1 = {
    .name = SUBGHZ_PROTOCOL_VW_1_NAME,
    .type = SubGhzProtocolTypeDynamic,
    .flag = SubGhzProtocolFlag_433 | SubGhzProtocolFlag_AM | SubGhzProtocolFlag_Decodable |
            SubGhzProtocolFlag_Load | SubGhzProtocolFlag_Save | SubGhzProtocolFlag_Send,
    .decoder = &subghz_protocol_vw_1_decoder,
    .encoder = &subghz_protocol_vw_1_encoder,
};

// --- LFSR (vw_1.rs:100-115) ---
// One clock: shift left, and on carry out XOR the feedback taps.
static uint32_t vw_1_tick(uint32_t state) {
    state <<= 1;
    if(state & 0x1000000UL) {
        state ^= VW_1_POLY;
    }
    return state & VW_1_STATE_MASK;
}

// The register advanced one press (23 ticks).
static uint32_t vw_1_step_state(uint32_t state) {
    for(uint8_t i = 0; i < VW_1_STEP_TICKS; i++) {
        state = vw_1_tick(state);
    }
    return state;
}

// --- frame <-> fields (vw_1.rs:117-164) ---
static uint8_t vw_1_frame_byte(uint64_t frame, uint8_t k) {
    return (uint8_t)((frame >> (8U * k)) & 0xFFU); // vw_1.rs:131
}

// Fields of the 60 frame bits, or false when the state is zero or the button is not
// Lock/Unlock (the only gate, there is no checksum) (vw_1.rs:128-144, 42-44).
static bool vw_1_parse(uint64_t frame, uint32_t* uid, uint32_t* state, uint8_t* button) {
    const uint8_t s0 = vw_1_frame_byte(frame, 4);
    const uint8_t s1 = vw_1_frame_byte(frame, 5);
    const uint8_t s2 = vw_1_frame_byte(frame, 6);
    const uint32_t st = (uint32_t)s0 | ((uint32_t)s1 << 8) | ((uint32_t)s2 << 16); // vw_1.rs:133
    const uint8_t btn = (uint8_t)((frame >> 56) & 0xFU); // vw_1.rs:134
    if(st == 0 || !(btn == VW_1_UNLOCK || btn == VW_1_LOCK)) {
        return false; // vw_1.rs:135-137
    }
    const uint8_t m = (uint8_t)(s0 ^ s1 ^ s2); // mask = XOR of the three state bytes (vw_1.rs:138)
    const uint32_t id = ((uint32_t)(vw_1_frame_byte(frame, 0) ^ m) << 24) |
                        ((uint32_t)(vw_1_frame_byte(frame, 1) ^ m) << 16) |
                        ((uint32_t)(vw_1_frame_byte(frame, 2) ^ m) << 8) |
                        (uint32_t)(vw_1_frame_byte(frame, 3) ^ m); // vw_1.rs:139-142
    *uid = id;
    *state = st;
    *button = btn;
    return true;
}

// The 60 frame bits from (uid, state, button) (vw_1.rs:146-164).
static uint64_t vw_1_build_frame(uint32_t uid, uint32_t state, uint8_t button) {
    const uint8_t s0 = (uint8_t)state;
    const uint8_t s1 = (uint8_t)(state >> 8);
    const uint8_t s2 = (uint8_t)(state >> 16);
    const uint8_t m = (uint8_t)(s0 ^ s1 ^ s2); // vw_1.rs:149
    const uint8_t by[7] = {
        (uint8_t)((uid >> 24) ^ m), // vw_1.rs:150-158
        (uint8_t)((uid >> 16) ^ m),
        (uint8_t)((uid >> 8) ^ m),
        (uint8_t)(uid ^ m),
        s0,
        s1,
        s2,
    };
    uint64_t frame = 0;
    for(uint8_t k = 0; k < 7; k++) {
        frame |= ((uint64_t)by[k]) << (8U * k); // vw_1.rs:160-162
    }
    frame |= ((uint64_t)(button & 0xFU)) << 56; // vw_1.rs:163
    return frame;
}

// Map a pressed D-pad direction to the VW-1 button nibble for the on-screen preview.
// Mirrors the enc get_upload switch: Up = Unlock, Down = Lock; otherwise keep captured.
static uint8_t vw_1_ui_button(uint8_t custom, uint8_t original_btn) {
    switch(custom) {
    case SUBGHZ_CUSTOM_BTN_UP:
        return VW_1_UNLOCK;
    case SUBGHZ_CUSTOM_BTN_DOWN:
        return VW_1_LOCK;
    case SUBGHZ_CUSTOM_BTN_OK:
    default:
        return original_btn;
    }
}

static const char* vw_1_btn_name(uint8_t button) {
    switch(button) {
    case VW_1_UNLOCK:
        return "Unlock"; // vw_1.rs:92-97
    case VW_1_LOCK:
        return "Lock";
    default:
        return "?";
    }
}

// Store parsed fields on the generic block. generic.data = 60-bit frame, serial = UID,
// btn = button nibble, cnt = 24-bit LFSR state (the rolling "counter", in the clear)
// (vw_1.rs:51-52, 166-178).
static void vw_1_parse_fields(SubGhzBlockGeneric* instance) {
    uint32_t uid = 0, state = 0;
    uint8_t button = 0;
    if(!vw_1_parse(instance->data, &uid, &state, &button)) return;
    instance->serial = uid;
    instance->btn = button;
    instance->cnt = state;
    instance->te = VW_1_UNIT_US;
    instance->data_count_bit = VW_1_FRAME_BITS;
}

// --- decoder ---
static void vw_1_reset_soft(SubGhzProtocolDecoderVw1* instance) {
    instance->step = Vw1StepIdle;
    instance->frame = 0;
    instance->count = 0;
    instance->decoder.decode_data = 0;
    instance->decoder.decode_count_bit = 0;
}

void* subghz_protocol_decoder_vw_1_alloc(SubGhzEnvironment* environment) {
    UNUSED(environment);
    SubGhzProtocolDecoderVw1* instance = malloc(sizeof(SubGhzProtocolDecoderVw1));
    memset(instance, 0, sizeof(SubGhzProtocolDecoderVw1));
    instance->base.protocol = &subghz_protocol_vw_1;
    instance->generic.protocol_name = instance->base.protocol->name;
    vw_1_reset_soft(instance);
    return instance;
}

void subghz_protocol_decoder_vw_1_free(void* context) {
    furi_check(context);
    free(context);
}

void subghz_protocol_decoder_vw_1_reset(void* context) {
    furi_check(context);
    vw_1_reset_soft(context);
}

// A pulse that fits nowhere: start over, taking a start-length carrier as the start pulse
// (vw_1.rs:246-250).
static void vw_1_restart(SubGhzProtocolDecoderVw1* instance, bool level, uint32_t duration) {
    if(level && vw_1_is_start(duration)) {
        instance->step = Vw1StepStartLow;
    } else {
        instance->step = Vw1StepIdle;
    }
}

static void vw_1_emit(SubGhzProtocolDecoderVw1* instance) {
    uint32_t uid = 0, state = 0;
    uint8_t button = 0;
    if(!vw_1_parse(instance->frame, &uid, &state, &button)) return; // gate (vw_1.rs:321)
    instance->generic.data = instance->frame;
    instance->generic.data_count_bit = VW_1_FRAME_BITS;
    vw_1_parse_fields(&instance->generic);
    if(!subghz_custom_btn_has_original()) {
        subghz_custom_btn_set_original(instance->generic.btn);
        subghz_custom_btn_set_max(2);
    }
    if(instance->base.callback) {
        instance->base.callback(&instance->base, instance->base.context);
    }
}

// Feed: the rust `feed` state machine, one frame per start pulse (vw_1.rs:275-327).
void subghz_protocol_decoder_vw_1_feed(void* context, bool level, uint32_t duration) {
    furi_check(context);
    SubGhzProtocolDecoderVw1* instance = context;

    switch(instance->step) {
    case Vw1StepIdle: // vw_1.rs:277-281
        if(level && vw_1_is_start(duration)) {
            instance->step = Vw1StepStartLow;
        }
        break;

    case Vw1StepStartLow: // vw_1.rs:282-288
        if(!level && vw_1_is_start(duration)) {
            instance->step = Vw1StepBitHigh;
            instance->frame = 0;
            instance->count = 0;
        } else {
            vw_1_restart(instance, level, duration);
        }
        break;

    case Vw1StepBitHigh: // vw_1.rs:289-293
        if(level && vw_1_is_short(duration)) {
            instance->step = Vw1StepBitLowShort;
        } else if(level && vw_1_is_long(duration)) {
            instance->step = Vw1StepBitLowLong;
        } else {
            vw_1_restart(instance, level, duration);
        }
        break;

    case Vw1StepBitLowShort: // short carrier then long pause -> 0 (vw_1.rs:294-310)
        if(!level && vw_1_is_long(duration)) {
            instance->count++;
            instance->decoder.decode_count_bit = instance->count;
            instance->step =
                (instance->count == VW_1_FRAME_BITS) ? Vw1StepStop : Vw1StepBitHigh;
        } else {
            vw_1_restart(instance, level, duration);
        }
        break;

    case Vw1StepBitLowLong: // long carrier then short pause -> 1 (vw_1.rs:294-310)
        if(!level && vw_1_is_short(duration)) {
            instance->frame |= (uint64_t)1 << instance->count; // LSB-first (vw_1.rs:304)
            instance->count++;
            instance->decoder.decode_count_bit = instance->count;
            instance->step =
                (instance->count == VW_1_FRAME_BITS) ? Vw1StepStop : Vw1StepBitHigh;
        } else {
            vw_1_restart(instance, level, duration);
        }
        break;

    case Vw1StepStop: // vw_1.rs:311-317
        if(level && (vw_1_is_long(duration) || vw_1_is_start(duration))) {
            instance->step = Vw1StepGap;
        } else {
            vw_1_restart(instance, level, duration);
        }
        break;

    case Vw1StepGap: // vw_1.rs:318-324
        if(!level && duration >= VW_1_GAP_MIN_US) {
            instance->step = Vw1StepIdle;
            vw_1_emit(instance);
        } else {
            vw_1_restart(instance, level, duration);
        }
        break;

    default:
        vw_1_reset_soft(instance);
        break;
    }

    instance->decoder.te_last = duration;
}

uint8_t subghz_protocol_decoder_vw_1_get_hash_data(void* context) {
    furi_check(context);
    SubGhzProtocolDecoderVw1* instance = context;
    uint64_t mix = instance->generic.data;
    return (uint8_t)(mix ^ (mix >> 8) ^ (mix >> 16) ^ (mix >> 24) ^ (mix >> 32) ^ (mix >> 40) ^
                     (mix >> 48) ^ (mix >> 56));
}

SubGhzProtocolStatus subghz_protocol_decoder_vw_1_serialize(
    void* context,
    FlipperFormat* flipper_format,
    SubGhzRadioPreset* preset) {
    furi_check(context);
    SubGhzProtocolDecoderVw1* instance = context;
    return subghz_block_generic_serialize(&instance->generic, flipper_format, preset);
}

SubGhzProtocolStatus
    subghz_protocol_decoder_vw_1_deserialize(void* context, FlipperFormat* flipper_format) {
    furi_check(context);
    SubGhzProtocolDecoderVw1* instance = context;
    SubGhzProtocolStatus ret = subghz_block_generic_deserialize(&instance->generic, flipper_format);
    if(ret == SubGhzProtocolStatusOk) {
        if(instance->generic.data_count_bit == VW_1_FRAME_BITS) {
            vw_1_parse_fields(&instance->generic);
        } else {
            ret = SubGhzProtocolStatusErrorValueBitCount;
        }
    }
    return ret;
}

void subghz_protocol_decoder_vw_1_get_string(void* context, FuriString* output) {
    furi_check(context);
    SubGhzProtocolDecoderVw1* instance = context;
    vw_1_parse_fields(&instance->generic);

    // Button is user-selectable (Lock/Unlock); the counter is the 24-bit register state.
    subghz_block_generic_global.btn_is_available = true;
    subghz_block_generic_global.cnt_is_available = true;
    subghz_block_generic_global.btn_length_bit = 4;
    subghz_block_generic_global.cnt_length_bit = 24;
    subghz_block_generic_global.current_btn = instance->generic.btn;
    subghz_block_generic_global.current_cnt = instance->generic.cnt;
    if(!subghz_custom_btn_has_original()) {
        subghz_custom_btn_set_original(instance->generic.btn);
    }
    subghz_custom_btn_set_max(2);

    // Preview the pressed D-pad button so the Btn line tracks Up=Unlock/Down=Lock.
    uint8_t display_btn = instance->generic.btn;
    uint8_t custom_btn_id = subghz_custom_btn_get();
    if(custom_btn_id != SUBGHZ_CUSTOM_BTN_OK) {
        display_btn = vw_1_ui_button(custom_btn_id, instance->generic.btn);
    }

    // Prints serial (UID), button name and the 24-bit register state (vw_1.rs:50-52).
    furi_string_cat_printf(
        output,
        "%s %dbit\r\n"
        "Sn:%08lX\r\n"
        "Btn:%s\r\n"
        "State:%06lX",
        instance->generic.protocol_name,
        VW_1_FRAME_BITS,
        (unsigned long)instance->generic.serial,
        vw_1_btn_name(display_btn),
        (unsigned long)(instance->generic.cnt & VW_1_STATE_MASK));
}

// --- encoder ---
// Build the pulses of a press: the frame VW_1_COPIES times (vw_1.rs:191-206).
static bool vw_1_get_upload(SubGhzProtocolEncoderVw1* instance) {
    LevelDuration* up = instance->encoder.upload;
    const size_t cap = VW_1_UPLOAD_CAPACITY;
    size_t index = 0;

    uint32_t uid = instance->generic.serial;
    uint8_t button = instance->generic.btn;
    uint32_t state = instance->generic.cnt & VW_1_STATE_MASK;

    // Button selection via the custom-button map (default: the captured button).
    if(!subghz_custom_btn_has_original()) {
        subghz_custom_btn_set_original(button);
        subghz_custom_btn_set_max(2);
    }
    {
        // D-pad -> button (Valkyrie map_get is a no-op, so map the id directly):
        // Up = Unlock, Down = Lock. 1 -> Unlock, 2 -> Lock otherwise keep captured.
        uint8_t code = button;
        switch(subghz_custom_btn_get()) {
        case SUBGHZ_CUSTOM_BTN_UP:
            code = VW_1_UNLOCK;
            break;
        case SUBGHZ_CUSTOM_BTN_DOWN:
            code = VW_1_LOCK;
            break;
        default:
            break;
        }
        subghz_block_generic_global_button_override_get(&code);
        if(code == VW_1_UNLOCK || code == VW_1_LOCK) {
            button = code;
        }
    }

    // The counter (register state) is in the clear, so roll it: advance one press
    // (23 ticks) to the next valid code (vw_1.rs:46-49, 181-188). An explicit counter
    // override, if set, names the raw next state instead.
    state = vw_1_step_state(state);
    subghz_block_generic_global_counter_override_get(&state);
    state &= VW_1_STATE_MASK;

    instance->generic.btn = button;
    instance->generic.cnt = state;

    uint64_t frame = vw_1_build_frame(uid, state, button);
    instance->generic.data = frame;
    instance->generic.data_count_bit = VW_1_FRAME_BITS;

    for(uint8_t copy = 0; copy < VW_1_COPIES; copy++) {
        if(index + 2 > cap) return false;
        up[index++] = level_duration_make(true, 3U * VW_1_UNIT_US); // start carrier (vw_1.rs:195)
        up[index++] = level_duration_make(false, 3U * VW_1_UNIT_US); // start pause (vw_1.rs:196)
        for(uint8_t i = 0; i < VW_1_FRAME_BITS; i++) {
            const bool one = ((frame >> i) & 1U) == 1U; // LSB-first (vw_1.rs:198)
            if(index + 2 > cap) return false;
            // 1: 2 units carrier + 1 unit pause; 0: 1 unit carrier + 2 units pause (vw_1.rs:199-200)
            up[index++] = level_duration_make(true, one ? (2U * VW_1_UNIT_US) : VW_1_UNIT_US);
            up[index++] = level_duration_make(false, one ? VW_1_UNIT_US : (2U * VW_1_UNIT_US));
        }
        if(index + 2 > cap) return false;
        up[index++] = level_duration_make(true, 2U * VW_1_UNIT_US); // stop carrier (vw_1.rs:202)
        // gap between copies, longer pause after the last (vw_1.rs:203)
        up[index++] = level_duration_make(
            false, (copy + 1 < VW_1_COPIES) ? VW_1_COPY_GAP_US : VW_1_END_GAP_US);
    }

    instance->encoder.size_upload = index;
    return index > 0 && index <= cap;
}

void* subghz_protocol_encoder_vw_1_alloc(SubGhzEnvironment* environment) {
    UNUSED(environment);
    SubGhzProtocolEncoderVw1* instance = malloc(sizeof(SubGhzProtocolEncoderVw1));
    memset(instance, 0, sizeof(SubGhzProtocolEncoderVw1));
    instance->base.protocol = &subghz_protocol_vw_1;
    instance->generic.protocol_name = instance->base.protocol->name;
    instance->encoder.repeat = VW_1_REPEAT_DEFAULT;
    instance->encoder.size_upload = VW_1_UPLOAD_CAPACITY;
    instance->encoder.upload = malloc(instance->encoder.size_upload * sizeof(LevelDuration));
    instance->encoder.is_running = false;
    return instance;
}

void subghz_protocol_encoder_vw_1_free(void* context) {
    furi_check(context);
    SubGhzProtocolEncoderVw1* instance = context;
    free(instance->encoder.upload);
    free(instance);
}

SubGhzProtocolStatus
    subghz_protocol_encoder_vw_1_deserialize(void* context, FlipperFormat* flipper_format) {
    furi_check(context);
    SubGhzProtocolEncoderVw1* instance = context;
    SubGhzProtocolStatus ret = subghz_block_generic_deserialize(&instance->generic, flipper_format);
    if(ret != SubGhzProtocolStatusOk) return ret;
    if(instance->generic.data_count_bit != VW_1_FRAME_BITS) {
        return SubGhzProtocolStatusErrorValueBitCount;
    }
    vw_1_parse_fields(&instance->generic);
    if(!subghz_custom_btn_has_original()) {
        subghz_custom_btn_set_original(instance->generic.btn);
        subghz_custom_btn_set_max(2);
    }
    flipper_format_read_uint32(flipper_format, "Repeat", (uint32_t*)&instance->encoder.repeat, 1);
    instance->encoder.front = 0;
    if(!vw_1_get_upload(instance)) return SubGhzProtocolStatusErrorEncoderGetUpload;
    instance->encoder.is_running = true;
    return SubGhzProtocolStatusOk;
}

void subghz_protocol_encoder_vw_1_stop(void* context) {
    SubGhzProtocolEncoderVw1* instance = context;
    instance->encoder.is_running = false;
    instance->encoder.front = 0;
}

LevelDuration subghz_protocol_encoder_vw_1_yield(void* context) {
    SubGhzProtocolEncoderVw1* instance = context;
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
