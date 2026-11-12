/**
 * KeyFob1 — 433.92 MHz 2-FSK (Preset2FSKDev476Async), phase-Manchester te 200/400.
 * Reverse-engineered from six live captures of the user's own car fob. One device,
 * fixed 37-bit serial across all captures, one-cold button, monotonic 10-bit
 * counter, 42-bit keyed authenticator.
 *
 * Frame (109 Manchester bits, MSB-first):
 *   [  0: 16]  preamble  0xFFFF  (sixteen 1s, fixed)
 *   [ 16: 53]  serial    37-bit  (fixed per fob)
 *   [ 53: 57]  button     4-bit  one-cold (exactly one 0: 0xD/0xB/0x7 observed)
 *   [ 57: 67]  counter   10-bit  (plaintext, +/-1 per press)
 *   [ 67:109]  auth      42-bit  (keyed AES-class authenticator; bits 99,108 fixed 0)
 *
 * DECODE-ONLY. The 42-bit authenticator is a keyed cipher with full avalanche per
 * counter step (~16.8/42 bits flip), so a counter-advancing ("rolling") code cannot
 * be forged without the device key — no encoder is mathematically possible. A
 * captured frame is re-transmittable via the firmware's built-in RAW send; this
 * protocol intentionally exposes no Send path rather than ship a replay that only
 * duplicates RAW.
 *
 * The Manchester line-decode is an inline port of the verified reference decoder
 * (kf1_decoder.py), itself a verbatim port of Flipper's manchester_advance, so the
 * firmware recovers exactly the bits the reference proved on all six captures.
 */
#include "keyfob1.h"

#include "../blocks/const.h"
#include "../blocks/decoder.h"
#include "../blocks/generic.h"
#include "../blocks/math.h"
#include "common.h"

#include <furi.h>
#include <furi_hal.h>

#define TAG "SubGhzProtocolKeyFob1"

#define KF1_TE         200  // Manchester half-bit
#define KF1_DELTA      100  // strict (< delta), matching the verified reference
#define KF1_GAP        1500 // inter-frame LOW gap that finalizes a frame
#define KF1_FRAME_BITS 109
#define KF1_MAX_BITS   256  // preamble runs + one frame, with slack

typedef enum {
    KF1StepReset = 0,
    KF1StepCollect,
} KF1Step;

struct SubGhzProtocolDecoderKeyFob1 {
    SubGhzProtocolDecoderBase base;
    SubGhzBlockDecoder decoder;
    SubGhzBlockGeneric generic;

    uint8_t step;
    uint8_t mstate; // manchester_advance state (0..3)
    uint16_t nbits;
    uint8_t bits[KF1_MAX_BITS];
};

SUBGHZ_ASSERT_DECODER_COMMON_LAYOUT(SubGhzProtocolDecoderKeyFob1);

static const SubGhzBlockConst subghz_protocol_keyfob1_const = {
    .te_short = KF1_TE,
    .te_long = KF1_TE * 2,
    .te_delta = KF1_DELTA,
    .min_count_bit_for_found = KF1_FRAME_BITS,
};

// ---- Manchester state machine (verbatim port of manchester_advance) ----
// states Start1=0 Mid1=1 Mid0=2 Start0=3 ; events ShortLow=0 ShortHigh=2 LongLow=4
// LongHigh=6 Reset=8. Reset state is Mid1(1), matching the verified reference.
static const uint8_t KF1_TRANS[4] = {0x01, 0x91, 0x9B, 0xFB};

static bool kf1_advance(uint8_t* state, uint8_t event, uint8_t* bit) {
    if(event == 8) {
        *state = 1;
        return false;
    }
    uint8_t ns = (uint8_t)((KF1_TRANS[*state] >> event) & 0x3);
    if(ns == *state) {
        *state = 1;
        return false;
    }
    *state = ns;
    if(ns == 2) {
        *bit = 0;
        return true;
    }
    if(ns == 1) {
        *bit = 1;
        return true;
    }
    return false;
}

static const char* kf1_btn_name(uint8_t btn) {
    switch(btn & 0xF) {
    case 0xD: return "btnD";
    case 0xB: return "btnB";
    case 0x7: return "btn7";
    case 0xE: return "btn0";
    default: return "btn?";
    }
}

// Evaluate the collected buffer. A real frame decodes to EXACTLY 109 Manchester bits
// between inter-frame LOW gaps; requiring that exact length is the primary
// discriminator (it rejects same-modulation protocols — e.g. Mitsubishi 2-FSK
// Manchester — whose preamble+frame decodes to a different bit count). Then the
// structural gate: 16b 0xFFFF preamble + one-cold button + two fixed framing zeros.
static void kf1_evaluate(SubGhzProtocolDecoderKeyFob1* instance) {
    if(instance->nbits != KF1_FRAME_BITS) return;
    const uint8_t* b = instance->bits;

    for(int i = 0; i < 16; i++)
        if(b[i] != 1) return; // preamble 0xFFFF
    int pc = b[53] + b[54] + b[55] + b[56];
    if(pc != 3) return; // one-cold button (exactly one 0)
    if(b[99] != 0 || b[108] != 0) return; // fixed framing bits

    // payload = b[16:109] (93 bits) -> data(top 64) + data_2(low 29)
    uint64_t data = 0;
    for(int i = 16; i < 80; i++) data = (data << 1) | b[i];
    uint32_t data2 = 0;
    for(int i = 80; i < 109; i++) data2 = (data2 << 1) | b[i];

    uint64_t serial = (data >> 27) & 0x1FFFFFFFFULL; // payload[0:37]
    uint8_t btn = (uint8_t)((data >> 23) & 0xF); // payload[37:41]
    uint32_t cnt = (uint32_t)((data >> 13) & 0x3FF); // payload[41:51]

    instance->decoder.decode_data = data;
    instance->decoder.decode_count_bit = KF1_FRAME_BITS;
    instance->generic.data = data;
    instance->generic.data_2 = data2;
    instance->generic.data_count_bit = KF1_FRAME_BITS;
    instance->generic.serial = (uint32_t)(serial & 0xFFFFFFFF);
    instance->generic.btn = btn;
    instance->generic.cnt = cnt;

    if(instance->base.callback)
        instance->base.callback(&instance->base, instance->base.context);
}

// ---- decoder ----
void* subghz_protocol_decoder_keyfob1_alloc(SubGhzEnvironment* environment) {
    UNUSED(environment);
    SubGhzProtocolDecoderKeyFob1* instance = malloc(sizeof(SubGhzProtocolDecoderKeyFob1));
    instance->base.protocol = &subghz_protocol_keyfob1;
    instance->generic.protocol_name = instance->base.protocol->name;
    subghz_protocol_decoder_keyfob1_reset(instance);
    return instance;
}

void subghz_protocol_decoder_keyfob1_free(void* context) {
    furi_assert(context);
    free(context);
}

void subghz_protocol_decoder_keyfob1_reset(void* context) {
    furi_assert(context);
    SubGhzProtocolDecoderKeyFob1* instance = context;
    instance->step = KF1StepReset;
    instance->mstate = 1; // Mid1
    instance->nbits = 0;
}

void subghz_protocol_decoder_keyfob1_feed(void* context, bool level, uint32_t duration) {
    furi_assert(context);
    SubGhzProtocolDecoderKeyFob1* instance = context;
    uint32_t te = subghz_protocol_keyfob1_const.te_short;
    uint32_t delta = subghz_protocol_keyfob1_const.te_delta;

    // Inter-frame gap (long LOW): finalize the frame, then resync. A long HIGH is
    // treated as a glitch (resync, keep bits) below, matching the reference.
    if(!level && duration > KF1_GAP) {
        kf1_evaluate(instance);
        instance->nbits = 0;
        instance->mstate = 1;
        return;
    }

    uint8_t event;
    if(DURATION_DIFF(duration, te) < delta) {
        event = level ? 2 : 0; // short
    } else if(DURATION_DIFF(duration, te * 2) < delta) {
        event = level ? 6 : 4; // long
    } else {
        instance->mstate = 1; // out-of-range glitch: resync, keep bits (reference parity)
        return;
    }

    uint8_t bit = 0;
    if(kf1_advance(&instance->mstate, event, &bit)) {
        if(instance->nbits < KF1_MAX_BITS) {
            instance->bits[instance->nbits++] = bit;
        } else {
            // Overrun without a gap: not a clean 109-bit frame. Drop and resync.
            instance->nbits = 0;
            instance->mstate = 1;
        }
    }
}

uint8_t subghz_protocol_decoder_keyfob1_get_hash_data(void* context) {
    furi_assert(context);
    SubGhzProtocolDecoderKeyFob1* instance = context;
    return subghz_protocol_blocks_get_hash_data(
        &instance->decoder, (instance->decoder.decode_count_bit / 8) + 1);
}

SubGhzProtocolStatus subghz_protocol_decoder_keyfob1_serialize(
    void* context,
    FlipperFormat* flipper_format,
    SubGhzRadioPreset* preset) {
    furi_assert(context);
    SubGhzProtocolDecoderKeyFob1* instance = context;
    SubGhzProtocolStatus ret =
        subghz_block_generic_serialize(&instance->generic, flipper_format, preset);
    if(ret == SubGhzProtocolStatusOk) {
        // data_2 holds the low 29 payload bits; persist the full frame.
        uint32_t d2 = (uint32_t)instance->generic.data_2;
        flipper_format_write_uint32(flipper_format, "Data2", &d2, 1);
    }
    return ret;
}

SubGhzProtocolStatus
    subghz_protocol_decoder_keyfob1_deserialize(void* context, FlipperFormat* flipper_format) {
    furi_assert(context);
    SubGhzProtocolDecoderKeyFob1* instance = context;
    SubGhzProtocolStatus ret = subghz_block_generic_deserialize_check_count_bit(
        &instance->generic, flipper_format, KF1_FRAME_BITS);
    if(ret != SubGhzProtocolStatusOk) return ret;
    uint32_t d2 = 0;
    flipper_format_rewind(flipper_format);
    if(flipper_format_read_uint32(flipper_format, "Data2", &d2, 1)) instance->generic.data_2 = d2;
    uint64_t data = instance->generic.data;
    instance->generic.serial = (uint32_t)((data >> 27) & 0xFFFFFFFF);
    instance->generic.btn = (uint8_t)((data >> 23) & 0xF);
    instance->generic.cnt = (uint32_t)((data >> 13) & 0x3FF);
    return SubGhzProtocolStatusOk;
}

void subghz_protocol_decoder_keyfob1_get_string(void* context, FuriString* output) {
    furi_assert(context);
    SubGhzProtocolDecoderKeyFob1* instance = context;
    uint64_t data = instance->generic.data;
    uint32_t data2 = (uint32_t)instance->generic.data_2;
    uint64_t serial = (data >> 27) & 0x1FFFFFFFFULL; // 37-bit
    uint8_t btn = (uint8_t)((data >> 23) & 0xF);
    uint32_t cnt = (uint32_t)((data >> 13) & 0x3FF);
    uint64_t auth = (((uint64_t)(data & 0x1FFF)) << 29) | data2; // 42-bit

    furi_string_cat_printf(
        output,
        "%s %dbit\r\n"
        "Sn:%09llX (37b)\r\n"
        "Btn:%X [%s]  Cnt:%03lX\r\n"
        "Auth:%011llX (42b, keyed)",
        instance->generic.protocol_name,
        instance->generic.data_count_bit,
        (unsigned long long)serial,
        btn,
        kf1_btn_name(btn),
        (unsigned long)cnt,
        (unsigned long long)auth);
}

// DECODE-ONLY: no encoder (authenticator unforgeable; replay = built-in RAW send).
const SubGhzProtocolDecoder subghz_protocol_keyfob1_decoder = {
    .alloc = subghz_protocol_decoder_keyfob1_alloc,
    .free = subghz_protocol_decoder_keyfob1_free,
    .feed = subghz_protocol_decoder_keyfob1_feed,
    .reset = subghz_protocol_decoder_keyfob1_reset,
    .get_hash_data = subghz_protocol_decoder_keyfob1_get_hash_data,
    .serialize = subghz_protocol_decoder_keyfob1_serialize,
    .deserialize = subghz_protocol_decoder_keyfob1_deserialize,
    .get_string = subghz_protocol_decoder_keyfob1_get_string,
};

const SubGhzProtocol subghz_protocol_keyfob1 = {
    .name = SUBGHZ_PROTOCOL_KEYFOB1_NAME,
    .type = SubGhzProtocolTypeDynamic,
    .flag = SubGhzProtocolFlag_433 | SubGhzProtocolFlag_FM | SubGhzProtocolFlag_Decodable |
            SubGhzProtocolFlag_Load | SubGhzProtocolFlag_Save,
    .decoder = &subghz_protocol_keyfob1_decoder,
    .encoder = NULL,
};
