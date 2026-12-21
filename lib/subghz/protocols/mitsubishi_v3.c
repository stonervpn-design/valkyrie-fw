/**
 * Mitsubishi V3 decoder/encoder — see mitsubishi_v3.h.
 *
 * Shares honda_v0.c's balanced pulse-pair state machine (short pair -> bit 0, long
 * pair -> bit 1; long-HIGH >=700us = frame terminator; preamble = >=16 short pairs;
 * 60-bit frame = 4-bit 0xF header + 56-bit payload). The authenticator byte6 is a
 * KEYLESS CRC-8 (poly 0x7F, init 0, MSB-first, no reflection) over the six payload
 * bytes [byte0, ctr, ser2, ser1, ser0, byte5]. The decoder validates this CRC and
 * accepts only matching frames (its discriminator from honda_v0, which does not).
 * Encoder rolls the counter +1 and recomputes the CRC (real rolling, not replay).
 */
#include "mitsubishi_v3.h"

#include "../blocks/const.h"
#include "../blocks/decoder.h"
#include "../blocks/encoder.h"
#include "../blocks/generic.h"
#include "../blocks/math.h"
#include "common.h"
#include "decode_plugin.h"
#include "../blocks/custom_btn_i.h"

#include <furi.h>
#include <furi_hal.h>

#define MV3_BTN_LOCK   0x3
#define MV3_BTN_UNLOCK 0x4

#define TAG "SubGhzProtocolMitsubishiV3"

// CRC-8, poly 0x7F, init 0x00, MSB-first, no reflection. Verified bit-exact against
// all 10 captured frames (device 0x75E7EC). `data` = the six payload bytes.
static uint8_t mv3_crc8(const uint8_t* data, size_t len) {
    uint8_t crc = 0;
    for(size_t i = 0; i < len; i++) {
        crc ^= data[i];
        for(int b = 0; b < 8; b++) {
            crc = (crc & 0x80) ? (uint8_t)((crc << 1) ^ 0x7F) : (uint8_t)(crc << 1);
        }
    }
    return crc;
}

// byte6 CRC over [byte0, ctr, serial(3), byte5] of a 56-bit payload value.
static uint8_t mv3_expected_crc(uint64_t val) {
    uint8_t bytes[6] = {
        (uint8_t)((val >> 48) & 0xFF), // byte0
        (uint8_t)((val >> 40) & 0xFF), // ctr
        (uint8_t)((val >> 32) & 0xFF), // serial hi
        (uint8_t)((val >> 24) & 0xFF), // serial mid
        (uint8_t)((val >> 16) & 0xFF), // serial lo
        (uint8_t)((val >> 8) & 0xFF), // byte5
    };
    return mv3_crc8(bytes, 6);
}

#define MV3_TE_SHORT     250
#define MV3_TE_LONG      500
#define MV3_DELTA        120
#define MV3_TERM         700 // a HIGH >= this is the frame terminator
#define MV3_PRE_MIN      16 // min short preamble pairs immediately before the frame
#define MV3_FRAME_BITS   60 // 4-bit header + 56-bit payload
#define MV3_PAYLOAD_BITS 56
#define MV3_HEADER       0xF

typedef enum {
    MV3StepReset = 0,
    MV3StepPreamble,
    MV3StepFrame,
} MV3Step;

struct SubGhzProtocolDecoderMitsubishiV3 {
    SubGhzProtocolDecoderBase base;
    SubGhzBlockDecoder decoder;
    SubGhzBlockGeneric generic;

    uint8_t step;
    bool have_hi;
    uint32_t hi_dur;
    uint16_t short_pre;
    uint8_t bits[MV3_FRAME_BITS + 2];
    uint16_t nbits;
};

SUBGHZ_ASSERT_DECODER_COMMON_LAYOUT(SubGhzProtocolDecoderMitsubishiV3);

struct SubGhzProtocolEncoderMitsubishiV3 {
    SubGhzProtocolEncoderBase base;
    SubGhzProtocolBlockEncoder encoder;
    SubGhzBlockGeneric generic;
};

SUBGHZ_ASSERT_ENCODER_GENERIC_LAYOUT(SubGhzProtocolEncoderMitsubishiV3);

static const SubGhzBlockConst subghz_protocol_mitsubishi_v3_const = {
    .te_short = MV3_TE_SHORT,
    .te_long = MV3_TE_LONG,
    .te_delta = MV3_DELTA,
    .min_count_bit_for_found = MV3_PAYLOAD_BITS,
};

static inline bool mv3_is_s(uint32_t d) {
    return DURATION_DIFF(d, subghz_protocol_mitsubishi_v3_const.te_short) <
           subghz_protocol_mitsubishi_v3_const.te_delta;
}
static inline bool mv3_is_l(uint32_t d) {
    return DURATION_DIFF(d, subghz_protocol_mitsubishi_v3_const.te_long) <
           subghz_protocol_mitsubishi_v3_const.te_delta;
}

static void mv3_reset_sm(SubGhzProtocolDecoderMitsubishiV3* instance) {
    instance->step = MV3StepReset;
    instance->short_pre = 0;
    instance->nbits = 0;
}

// Validate + emit the collected 60-bit frame (CRC-gated).
static void mv3_finish(SubGhzProtocolDecoderMitsubishiV3* instance) {
    if(instance->nbits != MV3_FRAME_BITS) return;
    const uint8_t* b = instance->bits;
    if(!(b[0] && b[1] && b[2] && b[3])) return; // header 0xF

    uint64_t val = 0; // 56-bit payload = bits[4:60]
    for(int i = 4; i < MV3_FRAME_BITS; i++) val = (val << 1) | b[i];

    uint32_t id = (uint32_t)((val >> 16) & 0xFFFFFF); // serial
    uint8_t byte5 = (uint8_t)((val >> 8) & 0xFF);
    uint8_t byte6 = (uint8_t)(val & 0xFF);
    uint8_t ctr = (uint8_t)((val >> 40) & 0xFF);

    if(id == 0 || id == 0xFFFFFF) return;
    if(byte6 != mv3_expected_crc(val)) return; // CRC discriminator

    instance->decoder.decode_data = val;
    instance->decoder.decode_count_bit = MV3_PAYLOAD_BITS;
    instance->generic.data = val;
    instance->generic.data_count_bit = MV3_PAYLOAD_BITS;
    instance->generic.serial = id;
    instance->generic.btn = byte5 & 0x0F;
    instance->generic.cnt = ctr;

    FURI_LOG_D(TAG, "Sn:%06lX Cnt:%02X Btn:%X Crc:%02X", (unsigned long)id, ctr, byte5 & 0x0F, byte6);

    if(instance->base.callback)
        instance->base.callback(&instance->base, instance->base.context);
}

static void mv3_cell(SubGhzProtocolDecoderMitsubishiV3* instance, bool ss, bool ll) {
    switch(instance->step) {
    case MV3StepReset:
        if(ss) {
            instance->step = MV3StepPreamble;
            instance->short_pre = 1;
        }
        break;
    case MV3StepPreamble:
        if(ss) {
            instance->short_pre++;
        } else if(ll && instance->short_pre >= MV3_PRE_MIN) {
            instance->step = MV3StepFrame;
            instance->nbits = 0;
            instance->bits[instance->nbits++] = 1; // first long pair = header MSB
        } else {
            mv3_reset_sm(instance);
        }
        break;
    case MV3StepFrame:
        if(instance->nbits < MV3_FRAME_BITS) instance->bits[instance->nbits++] = ll ? 1 : 0;
        if(instance->nbits >= MV3_FRAME_BITS) {
            mv3_finish(instance);
            mv3_reset_sm(instance);
        }
        break;
    }
}

void* subghz_protocol_decoder_mitsubishi_v3_alloc(SubGhzEnvironment* environment) {
    UNUSED(environment);
    SubGhzProtocolDecoderMitsubishiV3* instance =
        malloc(sizeof(SubGhzProtocolDecoderMitsubishiV3));
    instance->base.protocol = &subghz_protocol_mitsubishi_v3;
    instance->generic.protocol_name = instance->base.protocol->name;
    subghz_protocol_decoder_mitsubishi_v3_reset(instance);
    return instance;
}

void subghz_protocol_decoder_mitsubishi_v3_free(void* context) {
    furi_assert(context);
    free(context);
}

void subghz_protocol_decoder_mitsubishi_v3_reset(void* context) {
    furi_assert(context);
    SubGhzProtocolDecoderMitsubishiV3* instance = context;
    instance->have_hi = false;
    instance->hi_dur = 0;
    mv3_reset_sm(instance);
}

void subghz_protocol_decoder_mitsubishi_v3_feed(void* context, bool level, uint32_t duration) {
    furi_assert(context);
    SubGhzProtocolDecoderMitsubishiV3* instance = context;

    if(level) {
        if(duration >= MV3_TERM) {
            if(instance->step == MV3StepFrame) mv3_finish(instance);
            mv3_reset_sm(instance);
            instance->have_hi = false;
            return;
        }
        if(instance->have_hi) {
            if(instance->step == MV3StepFrame) mv3_finish(instance);
            mv3_reset_sm(instance);
        }
        instance->hi_dur = duration;
        instance->have_hi = true;
        return;
    }

    if(!instance->have_hi) {
        if(instance->step == MV3StepFrame) mv3_finish(instance);
        mv3_reset_sm(instance);
        return;
    }
    instance->have_hi = false;

    bool ss = mv3_is_s(instance->hi_dur) && mv3_is_s(duration);
    bool ll = mv3_is_l(instance->hi_dur) && mv3_is_l(duration);
    if(!ss && !ll) {
        if(instance->step == MV3StepFrame) mv3_finish(instance);
        mv3_reset_sm(instance);
        return;
    }
    mv3_cell(instance, ss, ll);
}

uint8_t subghz_protocol_decoder_mitsubishi_v3_get_hash_data(void* context) {
    furi_assert(context);
    SubGhzProtocolDecoderMitsubishiV3* instance = context;
    return subghz_protocol_blocks_get_hash_data(
        &instance->decoder, (instance->decoder.decode_count_bit / 8) + 1);
}

SubGhzProtocolStatus subghz_protocol_decoder_mitsubishi_v3_serialize(
    void* context,
    FlipperFormat* flipper_format,
    SubGhzRadioPreset* preset) {
    furi_assert(context);
    SubGhzProtocolDecoderMitsubishiV3* instance = context;
    return subghz_block_generic_serialize(&instance->generic, flipper_format, preset);
}

SubGhzProtocolStatus subghz_protocol_decoder_mitsubishi_v3_deserialize(
    void* context,
    FlipperFormat* flipper_format) {
    furi_assert(context);
    SubGhzProtocolDecoderMitsubishiV3* instance = context;
    SubGhzProtocolStatus ret = subghz_block_generic_deserialize_check_count_bit(
        &instance->generic, flipper_format, MV3_PAYLOAD_BITS);
    if(ret != SubGhzProtocolStatusOk) return ret;
    uint64_t val = instance->generic.data;
    instance->generic.serial = (uint32_t)((val >> 16) & 0xFFFFFF);
    instance->generic.btn = (uint8_t)((val >> 8) & 0x0F);
    instance->generic.cnt = (uint32_t)((val >> 40) & 0xFF);
    return SubGhzProtocolStatusOk;
}

void subghz_protocol_decoder_mitsubishi_v3_get_string(void* context, FuriString* output) {
    furi_assert(context);
    SubGhzProtocolDecoderMitsubishiV3* instance = context;
    const SubGhzDecodeInput input = {
        .decoder = context,
        .generic = &instance->generic,
        .extra = NULL,
        .extra_count = 0,
        .aux = NULL,
    };
    subghz_decode_plugin_get_string(instance->generic.protocol_name, &input, output);
}

const SubGhzProtocolDecoder subghz_protocol_mitsubishi_v3_decoder = {
    .alloc = subghz_protocol_decoder_mitsubishi_v3_alloc,
    .free = subghz_protocol_decoder_mitsubishi_v3_free,
    .feed = subghz_protocol_decoder_mitsubishi_v3_feed,
    .reset = subghz_protocol_decoder_mitsubishi_v3_reset,
    .get_hash_data = subghz_protocol_decoder_mitsubishi_v3_get_hash_data,
    .serialize = subghz_protocol_decoder_mitsubishi_v3_serialize,
    .deserialize = subghz_protocol_decoder_mitsubishi_v3_deserialize,
    .get_string = subghz_protocol_decoder_mitsubishi_v3_get_string,
};

// ============================================================================
// ENCODER — real rolling code (keyless CRC authenticator).
// ============================================================================

// NOTE: subghz_protocol_mitsubishi_v3 is UNREGISTERED (see protocol_items.c). This fob is
// handled by kia_v0.c, which relabels the double-send repeat "Mitsubishi V0". Kept in-tree
// (linker-GC'd) for reference; do not re-register without removing the Kia V0 path first.
#define MV3_PREAMBLE_PAIRS 24
#define MV3_TERM_HIGH      1000
#define MV3_TAIL_GAP       8000
#define MV3_UPLOAD_CAP     (2 * MV3_PREAMBLE_PAIRS + 2 * MV3_FRAME_BITS + 4)

void* subghz_protocol_encoder_mitsubishi_v3_alloc(SubGhzEnvironment* environment) {
    UNUSED(environment);
    SubGhzProtocolEncoderMitsubishiV3* instance =
        malloc(sizeof(SubGhzProtocolEncoderMitsubishiV3));
    instance->base.protocol = &subghz_protocol_mitsubishi_v3;
    instance->generic.protocol_name = instance->base.protocol->name;
    instance->encoder.repeat = 4;
    instance->encoder.size_upload = MV3_UPLOAD_CAP;
    instance->encoder.upload = malloc(MV3_UPLOAD_CAP * sizeof(LevelDuration));
    instance->encoder.is_running = false;
    return instance;
}

void subghz_protocol_encoder_mitsubishi_v3_free(void* context) {
    furi_assert(context);
    SubGhzProtocolEncoderMitsubishiV3* instance = context;
    free(instance->encoder.upload);
    free(instance);
}

static void mv3_emit_pair(SubGhzProtocolEncoderMitsubishiV3* instance, size_t* idx, bool is_long) {
    uint32_t te = is_long ? MV3_TE_LONG : MV3_TE_SHORT;
    instance->encoder.upload[(*idx)++] = level_duration_make(true, te);
    instance->encoder.upload[(*idx)++] = level_duration_make(false, te);
}

// Roll the counter +1, recompute the CRC byte6, preserve byte0/serial/button, emit
// [>=16 short preamble pairs][60-bit frame][long-HIGH terminator][gap].
static void mv3_build_upload(SubGhzProtocolEncoderMitsubishiV3* instance) {
    uint64_t val = instance->generic.data;
    uint8_t byte0 = (uint8_t)((val >> 48) & 0xFF);
    uint8_t ctr = (uint8_t)((val >> 40) & 0xFF);
    uint32_t serial = (uint32_t)((val >> 16) & 0xFFFFFF);
    uint8_t byte5 = (uint8_t)((val >> 8) & 0xFF);
    uint8_t button = byte5 & 0x0F;

    // Button selection via the D-pad custom-button map (default: the captured button).
    // Up = Lock, Down = Unlock.
    if(!subghz_custom_btn_has_original()) {
        subghz_custom_btn_set_original(button);
        subghz_custom_btn_set_max(2);
    }
    {
        uint8_t code = button;
        switch(subghz_custom_btn_get()) {
        case SUBGHZ_CUSTOM_BTN_UP:
            code = MV3_BTN_LOCK;
            break;
        case SUBGHZ_CUSTOM_BTN_DOWN:
            code = MV3_BTN_UNLOCK;
            break;
        default:
            break;
        }
        subghz_block_generic_global_button_override_get(&code);
        if(code == MV3_BTN_LOCK || code == MV3_BTN_UNLOCK) button = code;
    }
    byte5 = (uint8_t)((byte5 & 0xF0) | (button & 0x0F));

    // Counter is in the clear: roll +1 (or honor an explicit Set-Counter override).
    uint8_t new_ctr = (uint8_t)(ctr + 1);
    {
        uint32_t ovr = new_ctr;
        if(subghz_block_generic_global_counter_override_get(&ovr)) new_ctr = (uint8_t)(ovr & 0xFF);
    }
    uint64_t pay = ((uint64_t)byte0 << 48) | ((uint64_t)new_ctr << 40) |
                   ((uint64_t)serial << 16) | ((uint64_t)byte5 << 8);
    uint8_t new_b6 = mv3_expected_crc(pay); // CRC over [byte0,new_ctr,serial,byte5]
    pay |= new_b6;

    uint64_t frame = ((uint64_t)MV3_HEADER << MV3_PAYLOAD_BITS) | pay;

    size_t idx = 0;
    for(int i = 0; i < MV3_PREAMBLE_PAIRS; i++) mv3_emit_pair(instance, &idx, false);
    for(int i = MV3_FRAME_BITS - 1; i >= 0; i--) mv3_emit_pair(instance, &idx, (frame >> i) & 1);
    instance->encoder.upload[idx++] = level_duration_make(true, MV3_TERM_HIGH);
    instance->encoder.upload[idx++] = level_duration_make(false, MV3_TAIL_GAP);
    instance->encoder.size_upload = idx;

    instance->generic.data = pay;
    instance->generic.serial = serial;
    instance->generic.btn = button;
    instance->generic.cnt = new_ctr;
}

SubGhzProtocolStatus subghz_protocol_encoder_mitsubishi_v3_deserialize(
    void* context,
    FlipperFormat* flipper_format) {
    furi_assert(context);
    SubGhzProtocolEncoderMitsubishiV3* instance = context;
    SubGhzProtocolStatus res = subghz_block_generic_deserialize_check_count_bit(
        &instance->generic, flipper_format, MV3_PAYLOAD_BITS);
    if(res != SubGhzProtocolStatusOk) return res;
    flipper_format_rewind(flipper_format);
    flipper_format_read_uint32(flipper_format, "Repeat", (uint32_t*)&instance->encoder.repeat, 1);
    mv3_build_upload(instance);
    instance->encoder.front = 0;
    instance->encoder.is_running = true;
    return SubGhzProtocolStatusOk;
}

void subghz_protocol_encoder_mitsubishi_v3_stop(void* context) {
    SubGhzProtocolEncoderMitsubishiV3* instance = context;
    instance->encoder.is_running = false;
}

LevelDuration subghz_protocol_encoder_mitsubishi_v3_yield(void* context) {
    SubGhzProtocolEncoderMitsubishiV3* instance = context;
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

const SubGhzProtocolEncoder subghz_protocol_mitsubishi_v3_encoder = {
    .alloc = subghz_protocol_encoder_mitsubishi_v3_alloc,
    .free = subghz_protocol_encoder_mitsubishi_v3_free,
    .deserialize = subghz_protocol_encoder_mitsubishi_v3_deserialize,
    .stop = subghz_protocol_encoder_mitsubishi_v3_stop,
    .yield = subghz_protocol_encoder_mitsubishi_v3_yield,
};

const SubGhzProtocol subghz_protocol_mitsubishi_v3 = {
    .name = SUBGHZ_PROTOCOL_MITSUBISHI_V3_NAME,
    .type = SubGhzProtocolTypeDynamic,
    .flag = SubGhzProtocolFlag_433 | SubGhzProtocolFlag_FM | SubGhzProtocolFlag_Decodable |
            SubGhzProtocolFlag_Load | SubGhzProtocolFlag_Save | SubGhzProtocolFlag_Send,
    .decoder = &subghz_protocol_mitsubishi_v3_decoder,
    .encoder = &subghz_protocol_mitsubishi_v3_encoder,
};
