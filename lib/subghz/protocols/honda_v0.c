/**
 * Honda V0 decoder — see honda_v0.h. Faithful C port of the verified reference
 * (honda_v0_clone_VERIFIED.py): a balanced pulse-pair state machine.
 *
 * Pulses arrive one at a time (alternating HIGH/LOW). A "cell" is a (HIGH,LOW) pair;
 * short pair -> bit 0, long pair -> bit 1. A long-HIGH pulse (>=700us) is the frame
 * terminator. Preamble = >=16 short pairs; the frame starts on the first long pair
 * (header MSB '1') and is exactly 60 bits (4-bit 0xF header + 56-bit payload). Any
 * mixed/out-of-range pair, lone pulse, or long-HIGH ends the current frame. This
 * preamble-gated SM rejects the noise-latched false frames a bare sync-hunt admits.
 */
#include "honda_v0.h"

#include "../blocks/const.h"
#include "../blocks/decoder.h"
#include "../blocks/encoder.h"
#include "../blocks/generic.h"
#include "../blocks/math.h"
#include "common.h"
#include "decode_plugin.h"

#include <furi.h>
#include <furi_hal.h>

#define TAG "SubGhzProtocolHondaV0"

// GF(2^8) multiply, reduction poly x^8+x^5+1 (low byte 0x21); b may be 16-bit.
// Verified bit-exact against captured + leave-one-out frames (both Python and gcc).
static uint8_t hv0_gfmul(uint8_t a, uint16_t b) {
    uint8_t r = 0;
    for(int i = 0; i < 16; i++) {
        if((b >> i) & 1) {
            uint8_t t = a;
            for(int k = 0; k < i; k++) {
                uint8_t hi = t & 0x80;
                t = (uint8_t)(t << 1);
                if(hi) t ^= 0x21;
            }
            r ^= t;
        }
    }
    return r;
}

#define HV0_TE_SHORT     250
#define HV0_TE_LONG      500
#define HV0_DELTA        120
#define HV0_TERM         700 // a HIGH >= this is the frame terminator
#define HV0_PRE_MIN      16  // min short preamble pairs immediately before the frame
#define HV0_FRAME_BITS   60  // 4-bit header + 56-bit payload
#define HV0_PAYLOAD_BITS 56
#define HV0_HEADER       0xF
// Disambiguation vs Mitsubishi V3 (mitsubishi_v3.c): that fob shares this exact PWM
// framing (so Honda V0, which does not check byte6, otherwise claims it too and — being
// registered first — clobbers Mitsubishi V3 on the shared reset). It is distinguished by
// a keyless CRC-8 (poly 0x7F) in byte6. A 56-bit payload whose byte6 equals that CRC is
// the Mitsubishi fob with 255/256 confidence, so Honda V0 declines it and lets
// Mitsubishi V3 claim it. (We do NOT gate on preamble length: the fob sends ~320 pairs
// but the decoder's contiguous short-run counter reads far fewer under field noise, so a
// preamble threshold is unreliable.) Cost: a genuine Honda frame whose gfmul byte6
// coincidentally equals the CRC (1/256 of presses) is skipped — self-correcting on the
// next press (new counter -> new byte6).

// CRC-8, poly 0x7F, init 0, MSB-first, no reflection — the Mitsubishi V3 authenticator.
static uint8_t hv0_mitsu_crc8(uint64_t val) {
    const uint8_t bytes[6] = {
        (uint8_t)((val >> 48) & 0xFF), (uint8_t)((val >> 40) & 0xFF),
        (uint8_t)((val >> 32) & 0xFF), (uint8_t)((val >> 24) & 0xFF),
        (uint8_t)((val >> 16) & 0xFF), (uint8_t)((val >> 8) & 0xFF)};
    uint8_t crc = 0;
    for(int i = 0; i < 6; i++) {
        crc ^= bytes[i];
        for(int b = 0; b < 8; b++)
            crc = (crc & 0x80) ? (uint8_t)((crc << 1) ^ 0x7F) : (uint8_t)(crc << 1);
    }
    return crc;
}

typedef enum {
    HV0StepReset = 0,
    HV0StepPreamble,
    HV0StepFrame,
} HV0Step;

struct SubGhzProtocolDecoderHondaV0 {
    SubGhzProtocolDecoderBase base;
    SubGhzBlockDecoder decoder;
    SubGhzBlockGeneric generic;

    uint8_t step;
    bool have_hi; // a HIGH pulse is buffered, awaiting its LOW
    uint32_t hi_dur;
    uint16_t short_pre;
    uint8_t bits[HV0_FRAME_BITS + 2];
    uint16_t nbits;
};

SUBGHZ_ASSERT_DECODER_COMMON_LAYOUT(SubGhzProtocolDecoderHondaV0);

struct SubGhzProtocolEncoderHondaV0 {
    SubGhzProtocolEncoderBase base;
    SubGhzProtocolBlockEncoder encoder;
    SubGhzBlockGeneric generic;
};

SUBGHZ_ASSERT_ENCODER_GENERIC_LAYOUT(SubGhzProtocolEncoderHondaV0);

static const SubGhzBlockConst subghz_protocol_honda_v0_const = {
    .te_short = HV0_TE_SHORT,
    .te_long = HV0_TE_LONG,
    .te_delta = HV0_DELTA,
    .min_count_bit_for_found = HV0_PAYLOAD_BITS,
};

static inline bool hv0_is_s(uint32_t d) {
    return DURATION_DIFF(d, subghz_protocol_honda_v0_const.te_short) <
           subghz_protocol_honda_v0_const.te_delta;
}
static inline bool hv0_is_l(uint32_t d) {
    return DURATION_DIFF(d, subghz_protocol_honda_v0_const.te_long) <
           subghz_protocol_honda_v0_const.te_delta;
}

static void hv0_reset_sm(SubGhzProtocolDecoderHondaV0* instance) {
    instance->step = HV0StepReset;
    instance->short_pre = 0;
    instance->nbits = 0;
}

// Validate + emit the collected 60-bit frame.
static void hv0_finish(SubGhzProtocolDecoderHondaV0* instance) {
    if(instance->nbits != HV0_FRAME_BITS) return;
    const uint8_t* b = instance->bits;
    if(!(b[0] && b[1] && b[2] && b[3])) return; // header 0xF

    uint64_t val = 0; // 56-bit payload = bits[4:60]
    for(int i = 4; i < HV0_FRAME_BITS; i++) val = (val << 1) | b[i];

    uint32_t seq = (uint32_t)((val >> 40) & 0xFFFF); // cmd<<8 | counter
    uint32_t id = (uint32_t)((val >> 16) & 0xFFFFFF); // serial
    uint8_t byte5 = (uint8_t)((val >> 8) & 0xFF);
    uint8_t byte6 = (uint8_t)(val & 0xFF);

    if(id == 0 || id == 0xFFFFFF) return;
    if(seq == 0 || seq == 0xFFFF) return;

    // Decline frames that carry a valid Mitsubishi V3 CRC-8; mitsubishi_v3.c claims those.
    if(byte6 == hv0_mitsu_crc8(val)) return;

    instance->decoder.decode_data = val;
    instance->decoder.decode_count_bit = HV0_PAYLOAD_BITS;
    instance->generic.data = val;
    instance->generic.data_count_bit = HV0_PAYLOAD_BITS;
    instance->generic.serial = id;
    instance->generic.btn = byte5 & 0x0F;
    instance->generic.cnt = seq & 0xFF;

    FURI_LOG_D(
        TAG, "Sn:%06lX Seq:%04lX Btn:%X Hop:%02X%02X", (unsigned long)id, (unsigned long)seq,
        byte5 & 0x0F, byte5, byte6);

    if(instance->base.callback)
        instance->base.callback(&instance->base, instance->base.context);
}

// Advance the state machine with one classified cell (ss = short pair, ll = long pair).
static void hv0_cell(SubGhzProtocolDecoderHondaV0* instance, bool ss, bool ll) {
    switch(instance->step) {
    case HV0StepReset:
        if(ss) {
            instance->step = HV0StepPreamble;
            instance->short_pre = 1;
        }
        break;
    case HV0StepPreamble:
        if(ss) {
            instance->short_pre++;
        } else if(ll && instance->short_pre >= HV0_PRE_MIN) {
            instance->step = HV0StepFrame;
            instance->nbits = 0;
            instance->bits[instance->nbits++] = 1; // first long pair = header MSB
        } else {
            hv0_reset_sm(instance);
        }
        break;
    case HV0StepFrame:
        if(instance->nbits < HV0_FRAME_BITS) instance->bits[instance->nbits++] = ll ? 1 : 0;
        if(instance->nbits >= HV0_FRAME_BITS) {
            hv0_finish(instance);
            hv0_reset_sm(instance);
        }
        break;
    }
}

void* subghz_protocol_decoder_honda_v0_alloc(SubGhzEnvironment* environment) {
    UNUSED(environment);
    SubGhzProtocolDecoderHondaV0* instance = malloc(sizeof(SubGhzProtocolDecoderHondaV0));
    instance->base.protocol = &subghz_protocol_honda_v0;
    instance->generic.protocol_name = instance->base.protocol->name;
    subghz_protocol_decoder_honda_v0_reset(instance);
    return instance;
}

void subghz_protocol_decoder_honda_v0_free(void* context) {
    furi_assert(context);
    free(context);
}

void subghz_protocol_decoder_honda_v0_reset(void* context) {
    furi_assert(context);
    SubGhzProtocolDecoderHondaV0* instance = context;
    instance->have_hi = false;
    instance->hi_dur = 0;
    hv0_reset_sm(instance);
}

void subghz_protocol_decoder_honda_v0_feed(void* context, bool level, uint32_t duration) {
    furi_assert(context);
    SubGhzProtocolDecoderHondaV0* instance = context;

    if(level) {
        // HIGH. A long HIGH is the frame terminator, not part of a pair.
        if(duration >= HV0_TERM) {
            if(instance->step == HV0StepFrame) hv0_finish(instance);
            hv0_reset_sm(instance);
            instance->have_hi = false;
            return;
        }
        if(instance->have_hi) {
            // Two HIGHs with no intervening LOW: broken alternation -> end frame.
            if(instance->step == HV0StepFrame) hv0_finish(instance);
            hv0_reset_sm(instance);
        }
        instance->hi_dur = duration;
        instance->have_hi = true;
        return;
    }

    // LOW: complete the (HIGH,LOW) pair.
    if(!instance->have_hi) {
        if(instance->step == HV0StepFrame) hv0_finish(instance);
        hv0_reset_sm(instance);
        return;
    }
    instance->have_hi = false;

    bool ss = hv0_is_s(instance->hi_dur) && hv0_is_s(duration);
    bool ll = hv0_is_l(instance->hi_dur) && hv0_is_l(duration);
    if(!ss && !ll) {
        // mixed / out-of-range pair
        if(instance->step == HV0StepFrame) hv0_finish(instance);
        hv0_reset_sm(instance);
        return;
    }
    hv0_cell(instance, ss, ll);
}

uint8_t subghz_protocol_decoder_honda_v0_get_hash_data(void* context) {
    furi_assert(context);
    SubGhzProtocolDecoderHondaV0* instance = context;
    return subghz_protocol_blocks_get_hash_data(
        &instance->decoder, (instance->decoder.decode_count_bit / 8) + 1);
}

SubGhzProtocolStatus subghz_protocol_decoder_honda_v0_serialize(
    void* context,
    FlipperFormat* flipper_format,
    SubGhzRadioPreset* preset) {
    furi_assert(context);
    SubGhzProtocolDecoderHondaV0* instance = context;
    return subghz_block_generic_serialize(&instance->generic, flipper_format, preset);
}

SubGhzProtocolStatus
    subghz_protocol_decoder_honda_v0_deserialize(void* context, FlipperFormat* flipper_format) {
    furi_assert(context);
    SubGhzProtocolDecoderHondaV0* instance = context;
    SubGhzProtocolStatus ret = subghz_block_generic_deserialize_check_count_bit(
        &instance->generic, flipper_format, HV0_PAYLOAD_BITS);
    if(ret != SubGhzProtocolStatusOk) return ret;
    uint64_t val = instance->generic.data;
    instance->generic.serial = (uint32_t)((val >> 16) & 0xFFFFFF);
    instance->generic.btn = (uint8_t)((val >> 8) & 0x0F);
    instance->generic.cnt = (uint32_t)((val >> 40) & 0xFF);
    return SubGhzProtocolStatusOk;
}

void subghz_protocol_decoder_honda_v0_get_string(void* context, FuriString* output) {
    furi_assert(context);
    SubGhzProtocolDecoderHondaV0* instance = context;
    // get_string offloaded to the SD .fal (decode_honda_v0) to reclaim firmware flash.
    const SubGhzDecodeInput input = {
        .decoder = context,
        .generic = &instance->generic,
        .extra = NULL,
        .extra_count = 0,
        .aux = NULL,
    };
    subghz_decode_plugin_get_string(instance->generic.protocol_name, &input, output);
}

const SubGhzProtocolDecoder subghz_protocol_honda_v0_decoder = {
    .alloc = subghz_protocol_decoder_honda_v0_alloc,
    .free = subghz_protocol_decoder_honda_v0_free,
    .feed = subghz_protocol_decoder_honda_v0_feed,
    .reset = subghz_protocol_decoder_honda_v0_reset,
    .get_hash_data = subghz_protocol_decoder_honda_v0_get_hash_data,
    .serialize = subghz_protocol_decoder_honda_v0_serialize,
    .deserialize = subghz_protocol_decoder_honda_v0_deserialize,
    .get_string = subghz_protocol_decoder_honda_v0_get_string,
};

const SubGhzProtocolEncoder subghz_protocol_honda_v0_encoder = {
    .alloc = subghz_protocol_encoder_honda_v0_alloc,
    .free = subghz_protocol_encoder_honda_v0_free,
    .deserialize = subghz_protocol_encoder_honda_v0_deserialize,
    .stop = subghz_protocol_encoder_honda_v0_stop,
    .yield = subghz_protocol_encoder_honda_v0_yield,
};

const SubGhzProtocol subghz_protocol_honda_v0 = {
    .name = SUBGHZ_PROTOCOL_HONDA_V0_NAME,
    .type = SubGhzProtocolTypeDynamic,
    .flag = SubGhzProtocolFlag_433 | SubGhzProtocolFlag_FM | SubGhzProtocolFlag_Decodable |
            SubGhzProtocolFlag_Load | SubGhzProtocolFlag_Save | SubGhzProtocolFlag_Send,
    .decoder = &subghz_protocol_honda_v0_decoder,
    .encoder = &subghz_protocol_honda_v0_encoder,
};

// ============================================================================
// ENCODER — real rolling code (computes the authenticator; see honda_v0.h).
// ============================================================================

#define HV0_PREAMBLE_PAIRS 24
#define HV0_TERM_HIGH      1000
#define HV0_TAIL_GAP       8000
// upload capacity: preamble pairs*2 + 60 frame bits*2 + terminator(2), with slack
#define HV0_UPLOAD_CAP     (2 * HV0_PREAMBLE_PAIRS + 2 * HV0_FRAME_BITS + 4)

void* subghz_protocol_encoder_honda_v0_alloc(SubGhzEnvironment* environment) {
    UNUSED(environment);
    SubGhzProtocolEncoderHondaV0* instance = malloc(sizeof(SubGhzProtocolEncoderHondaV0));
    instance->base.protocol = &subghz_protocol_honda_v0;
    instance->generic.protocol_name = instance->base.protocol->name;
    instance->encoder.repeat = 4;
    instance->encoder.size_upload = HV0_UPLOAD_CAP;
    instance->encoder.upload = malloc(HV0_UPLOAD_CAP * sizeof(LevelDuration));
    instance->encoder.is_running = false;
    return instance;
}

void subghz_protocol_encoder_honda_v0_free(void* context) {
    furi_assert(context);
    SubGhzProtocolEncoderHondaV0* instance = context;
    free(instance->encoder.upload);
    free(instance);
}

static void hv0_emit_pair(SubGhzProtocolEncoderHondaV0* instance, size_t* idx, bool is_long) {
    uint32_t te = is_long ? HV0_TE_LONG : HV0_TE_SHORT; // balanced HIGH+LOW pair
    instance->encoder.upload[(*idx)++] = level_duration_make(true, te);
    instance->encoder.upload[(*idx)++] = level_duration_make(false, te);
}

// Build the pulse-pair waveform for the NEXT rolling code: recover the per-device
// constant K from the loaded frame, increment the counter, recompute byte6 by the
// GF(2^8) law, set byte5-hi to the OEM-canonical 0x5, and emit
// [>=16 short preamble pairs][60-bit frame as pairs: bit1=long, bit0=short][long-HIGH
// terminator][gap]. The emitted code is one the fob has never sent (not replay).
static void hv0_build_upload(SubGhzProtocolEncoderHondaV0* instance) {
    uint64_t val = instance->generic.data; // loaded 56-bit payload
    uint8_t byte0 = (uint8_t)((val >> 48) & 0xFF); // cmd/button byte
    uint8_t ctr = (uint8_t)((val >> 40) & 0xFF); // 8-bit counter
    uint32_t serial = (uint32_t)((val >> 16) & 0xFFFFFF);
    uint8_t byte5 = (uint8_t)((val >> 8) & 0xFF);
    uint8_t byte6 = (uint8_t)(val & 0xFF);
    uint8_t button = byte5 & 0x0F;

    uint8_t k = (uint8_t)(byte6 ^ hv0_gfmul(0x52, ctr)); // self-calibrate device/block constant
    uint8_t new_ctr = (uint8_t)(ctr + 1); // roll forward one code
    uint8_t new_b6 = (uint8_t)(hv0_gfmul(0x52, new_ctr) ^ k);
    uint8_t new_b5 = (uint8_t)(0x50 | button); // byte5-hi = OEM canonical 0x5

    uint64_t pay = ((uint64_t)byte0 << 48) | ((uint64_t)new_ctr << 40) |
                   ((uint64_t)serial << 16) | ((uint64_t)new_b5 << 8) | new_b6;
    uint64_t frame = ((uint64_t)HV0_HEADER << HV0_PAYLOAD_BITS) | pay; // 60-bit: 0xF + payload

    size_t idx = 0;
    for(int i = 0; i < HV0_PREAMBLE_PAIRS; i++) hv0_emit_pair(instance, &idx, false);
    for(int i = HV0_FRAME_BITS - 1; i >= 0; i--) hv0_emit_pair(instance, &idx, (frame >> i) & 1);
    instance->encoder.upload[idx++] = level_duration_make(true, HV0_TERM_HIGH); // terminator
    instance->encoder.upload[idx++] = level_duration_make(false, HV0_TAIL_GAP);
    instance->encoder.size_upload = idx;

    // reflect the transmitted (rolled) frame so get_string / re-save show the new code
    instance->generic.data = pay;
    instance->generic.serial = serial;
    instance->generic.btn = button;
    instance->generic.cnt = new_ctr;
}

SubGhzProtocolStatus
    subghz_protocol_encoder_honda_v0_deserialize(void* context, FlipperFormat* flipper_format) {
    furi_assert(context);
    SubGhzProtocolEncoderHondaV0* instance = context;
    SubGhzProtocolStatus res = subghz_block_generic_deserialize_check_count_bit(
        &instance->generic, flipper_format, HV0_PAYLOAD_BITS);
    if(res != SubGhzProtocolStatusOk) return res;
    flipper_format_rewind(flipper_format);
    flipper_format_read_uint32(flipper_format, "Repeat", (uint32_t*)&instance->encoder.repeat, 1);
    hv0_build_upload(instance);
    /* Full rolling emulation: persist the rolled payload back to Key so the next send
     * (hold re-arm) continues from the advanced counter instead of re-reading the base
     * frame and emitting base+1 forever. */
    {
        uint8_t key_data[sizeof(uint64_t)];
        for(size_t i = 0; i < sizeof(uint64_t); i++) {
            key_data[sizeof(uint64_t) - 1 - i] =
                (uint8_t)((instance->generic.data >> (i * 8)) & 0xFF);
        }
        flipper_format_rewind(flipper_format);
        flipper_format_update_hex(flipper_format, "Key", key_data, sizeof(uint64_t));
    }
    instance->encoder.front = 0;
    instance->encoder.is_running = true;
    return SubGhzProtocolStatusOk;
}

void subghz_protocol_encoder_honda_v0_stop(void* context) {
    SubGhzProtocolEncoderHondaV0* instance = context;
    instance->encoder.is_running = false;
}

LevelDuration subghz_protocol_encoder_honda_v0_yield(void* context) {
    SubGhzProtocolEncoderHondaV0* instance = context;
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
