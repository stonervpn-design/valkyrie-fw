/**
 * Mitsubishi V2 — Mitsubishi RKE, 2-FSK 433.92 MHz, phase-Manchester te 200/400,
 * 16-bit sync 0x8930, 96-bit frame. This is the arke-reference "MitsubishiV0"
 * (sync 0x8930) that the firmware's mitsubishi_v0.c (250/500 byte-invert, sync-less)
 * does NOT decode. Verified against real captures (serial 0x790370, one fob, a
 * continuous 8-bit counter across 4 separately-captured files).
 *
 * Frame (96 bits, MSB-first from the sync):
 *   [0:16]  sync    0x8930   (fixed)
 *   [16:40] serial  24-bit   (fixed per fob)
 *   [40:48] button  8-bit    (&0xFE: 0x16=Lock, 0x46=Unlock, 0x26=Btn3)
 *   [48:56] counter 8-bit    (rolling, +2/press, wraps)
 *   [56:96] hop     40-bit   (encrypted rolling payload — not predictable)
 *
 * DECODE-ONLY. A 4-angle cryptanalysis of 61 frames proved the 40-bit hop is a
 * strong keyed nonlinear cipher (AES-class): the fob (FCC ID CWTWB1G767) uses an
 * NXP PCF7961M = HITAG-AES (ID4A) secure element — NOT KeeLoq, NOT Hitag2. Only 6
 * of 40 bits are structural and 8 are a linear checksum; the rest are AES-class and
 * unforgeable without the per-device key. A rolling encoder is cryptographically
 * impossible; a captured frame is re-transmittable via the built-in RAW send.
 */
#include "mitsubishi_v2.h"

#include "../blocks/const.h"
#include "../blocks/decoder.h"
#include "../blocks/encoder.h"
#include "../blocks/generic.h"
#include "../blocks/math.h"
#include "common.h"

#include <furi.h>
#include <furi_hal.h>

#define TAG "SubGhzProtocolMitsubishiV2"

#define MV2_TE          200   // Manchester half-bit
#define MV2_DELTA       90
#define MV2_SYNC        0x8930
#define MV2_SYNC_BITS   16
#define MV2_FRAME_BITS  96
#define MV2_MAX_BITS    168   // preamble 1s + a frame
#define MV2_PREAMBLE_TX 24    // encoder preamble half-bits
#define MV2_BURSTS      3

typedef enum {
    MV2StepReset = 0,
    MV2StepCollect,
} MV2Step;

struct SubGhzProtocolDecoderMitsubishiV2 {
    SubGhzProtocolDecoderBase base;
    SubGhzBlockDecoder decoder;
    SubGhzBlockGeneric generic;

    uint8_t step;
    bool phase;      // true = BOUNDARY, false = DATA
    uint16_t nbits;
    uint8_t bits[MV2_MAX_BITS];

    uint32_t last_serial; // repeat gate (require 2 consecutive frames, same serial)
    bool have_last;
};

SUBGHZ_ASSERT_DECODER_COMMON_LAYOUT(SubGhzProtocolDecoderMitsubishiV2);

static const SubGhzBlockConst subghz_protocol_mitsubishi_v2_const = {
    .te_short = MV2_TE,
    .te_long = MV2_TE * 2,
    .te_delta = MV2_DELTA,
    .min_count_bit_for_found = MV2_FRAME_BITS,
};

// ---- field helpers ----
static const char* mv2_btn_name(uint8_t btn) {
    switch(btn & 0xFE) {
    case 0x16: return "Lock";
    case 0x46: return "Unlock";
    case 0x26: return "Btn3";
    default: return "Unknown";
    }
}

static bool mv2_serial_degenerate(uint32_t s) {
    return s == 0 || s == 0xFFFFFF || s == 0x555555 || s == 0xAAAAAA;
}

// Search the collected bit buffer for the 16-bit sync 0x8930, return start index
// of the sync (frame start) or -1.
static int mv2_find_sync(const uint8_t* bits, int n) {
    if(n < MV2_SYNC_BITS + 64) return -1;
    for(int i = 0; i + MV2_SYNC_BITS + 64 <= n; i++) {
        uint16_t w = 0;
        for(int j = 0; j < MV2_SYNC_BITS; j++) w = (uint16_t)((w << 1) | bits[i + j]);
        if(w == MV2_SYNC) return i;
    }
    return -1;
}

static void mv2_process(SubGhzProtocolDecoderMitsubishiV2* instance) {
    int n = instance->nbits;
    int sp = mv2_find_sync(instance->bits, n);
    if(sp < 0) return;
    int data_len = n - sp;
    if(data_len < 80) return;
    if(data_len > MV2_FRAME_BITS) data_len = MV2_FRAME_BITS;

    uint64_t data = 0;    // bits [sp : sp+64]  (sync+serial+btn+cnt+hop_hi8)
    for(int i = 0; i < 64 && i < data_len; i++)
        data = (data << 1) | instance->bits[sp + i];
    uint32_t data2 = 0;   // bits [sp+64 : sp+96]  (hop low 32)
    int lo = 0;
    for(int i = 64; i < data_len; i++) {
        data2 = (data2 << 1) | instance->bits[sp + i];
        lo++;
    }
    if(lo < 32) data2 <<= (32 - lo);

    uint32_t serial = (uint32_t)((data >> 24) & 0xFFFFFF);
    uint8_t btn = (uint8_t)((data >> 16) & 0xFF);
    uint8_t cnt = (uint8_t)((data >> 8) & 0xFF);
    if(mv2_serial_degenerate(serial)) return;

    // Repeat gate: a real fob repeats; require two consecutive frames with the
    // same serial before surfacing. Kills one-off 0x8930 noise matches.
    if(!instance->have_last || instance->last_serial != serial) {
        instance->have_last = true;
        instance->last_serial = serial;
        return;
    }

    instance->generic.data = data;
    instance->generic.data_2 = data2;
    instance->generic.data_count_bit = MV2_FRAME_BITS;
    instance->generic.serial = serial;
    instance->generic.btn = btn;
    instance->generic.cnt = cnt;

    if(instance->base.callback)
        instance->base.callback(&instance->base, instance->base.context);
}

// ---- decoder ----
void* subghz_protocol_decoder_mitsubishi_v2_alloc(SubGhzEnvironment* environment) {
    UNUSED(environment);
    SubGhzProtocolDecoderMitsubishiV2* instance =
        malloc(sizeof(SubGhzProtocolDecoderMitsubishiV2));
    instance->base.protocol = &subghz_protocol_mitsubishi_v2;
    instance->generic.protocol_name = instance->base.protocol->name;
    instance->last_serial = 0;
    instance->have_last = false;
    subghz_protocol_decoder_mitsubishi_v2_reset(instance);
    return instance;
}

void subghz_protocol_decoder_mitsubishi_v2_free(void* context) {
    furi_assert(context);
    free(context);
}

void subghz_protocol_decoder_mitsubishi_v2_reset(void* context) {
    furi_assert(context);
    SubGhzProtocolDecoderMitsubishiV2* instance = context;
    instance->step = MV2StepReset;
    instance->phase = false;
    instance->nbits = 0;
}

static void mv2_append(SubGhzProtocolDecoderMitsubishiV2* instance, uint8_t bit) {
    if(instance->nbits < MV2_MAX_BITS) instance->bits[instance->nbits++] = bit;
}

void subghz_protocol_decoder_mitsubishi_v2_feed(void* context, bool level, uint32_t duration) {
    furi_assert(context);
    SubGhzProtocolDecoderMitsubishiV2* instance = context;
    uint32_t te = subghz_protocol_mitsubishi_v2_const.te_short;
    uint32_t delta = subghz_protocol_mitsubishi_v2_const.te_delta;
    bool is_s = DURATION_DIFF(duration, te) <= delta;
    bool is_l = DURATION_DIFF(duration, te * 2) <= delta;

    switch(instance->step) {
    case MV2StepReset:
        if(is_s) {
            instance->step = MV2StepCollect;
            instance->nbits = 0;
            instance->phase = false; // DATA
        }
        break;
    case MV2StepCollect:
        if(instance->nbits >= MV2_MAX_BITS - 1) {
            mv2_process(instance);
            instance->step = MV2StepReset;
            break;
        }
        if(is_s) {
            if(instance->phase) {
                instance->phase = false; // BOUNDARY -> DATA (no bit)
            } else {
                mv2_append(instance, level ? 0 : 1); // DATA: emit, -> BOUNDARY
                instance->phase = true;
            }
        } else if(is_l) {
            if(instance->phase) {
                mv2_append(instance, level ? 1 : 0); // BOUNDARY + long
            } else {
                mv2_append(instance, level ? 0 : 1); // DATA + long
            }
        } else {
            mv2_process(instance);
            instance->step = MV2StepReset;
        }
        break;
    }
}

uint8_t subghz_protocol_decoder_mitsubishi_v2_get_hash_data(void* context) {
    furi_assert(context);
    SubGhzProtocolDecoderMitsubishiV2* instance = context;
    return subghz_protocol_blocks_get_hash_data(
        &instance->decoder, (instance->decoder.decode_count_bit / 8) + 1);
}

SubGhzProtocolStatus subghz_protocol_decoder_mitsubishi_v2_serialize(
    void* context,
    FlipperFormat* flipper_format,
    SubGhzRadioPreset* preset) {
    furi_assert(context);
    SubGhzProtocolDecoderMitsubishiV2* instance = context;
    SubGhzProtocolStatus ret = subghz_block_generic_serialize(&instance->generic, flipper_format, preset);
    if(ret == SubGhzProtocolStatusOk) {
        // data_2 holds the low 32 hop bits; persist so replay reproduces the full frame.
        uint32_t d2 = (uint32_t)instance->generic.data_2;
        flipper_format_write_uint32(flipper_format, "Data2", &d2, 1);
    }
    return ret;
}

SubGhzProtocolStatus
    subghz_protocol_decoder_mitsubishi_v2_deserialize(void* context, FlipperFormat* flipper_format) {
    furi_assert(context);
    SubGhzProtocolDecoderMitsubishiV2* instance = context;
    SubGhzProtocolStatus ret = subghz_block_generic_deserialize_check_count_bit(
        &instance->generic, flipper_format, MV2_FRAME_BITS);
    if(ret != SubGhzProtocolStatusOk) return ret;
    uint32_t d2 = 0;
    flipper_format_rewind(flipper_format);
    if(flipper_format_read_uint32(flipper_format, "Data2", &d2, 1)) instance->generic.data_2 = d2;
    instance->generic.serial = (uint32_t)((instance->generic.data >> 24) & 0xFFFFFF);
    instance->generic.btn = (uint8_t)((instance->generic.data >> 16) & 0xFF);
    instance->generic.cnt = (uint8_t)((instance->generic.data >> 8) & 0xFF);
    return SubGhzProtocolStatusOk;
}

void subghz_protocol_decoder_mitsubishi_v2_get_string(void* context, FuriString* output) {
    furi_assert(context);
    SubGhzProtocolDecoderMitsubishiV2* instance = context;
    uint8_t btn = (uint8_t)((instance->generic.data >> 16) & 0xFF);
    uint64_t hop = (((uint64_t)(instance->generic.data & 0xFF)) << 32) |
                   (uint32_t)instance->generic.data_2;
    furi_string_cat_printf(
        output,
        "%s %dbit\r\n"
        "Key:%012llX%03lX\r\n"
        "Sn:%06lX Btn:%02X [%s]\r\n"
        "Cnt:%02lX Hop:%010llX",
        instance->generic.protocol_name,
        instance->generic.data_count_bit,
        (unsigned long long)instance->generic.data,
        (unsigned long)((uint32_t)instance->generic.data_2 >> 20),
        (unsigned long)instance->generic.serial,
        btn,
        mv2_btn_name(btn),
        (unsigned long)(instance->generic.cnt & 0xFF),
        (unsigned long long)hop);
}

// ---- decoder vtable (decode-only) ----
const SubGhzProtocolDecoder subghz_protocol_mitsubishi_v2_decoder = {
    .alloc = subghz_protocol_decoder_mitsubishi_v2_alloc,
    .free = subghz_protocol_decoder_mitsubishi_v2_free,
    .feed = subghz_protocol_decoder_mitsubishi_v2_feed,
    .reset = subghz_protocol_decoder_mitsubishi_v2_reset,
    .get_hash_data = subghz_protocol_decoder_mitsubishi_v2_get_hash_data,
    .serialize = subghz_protocol_decoder_mitsubishi_v2_serialize,
    .deserialize = subghz_protocol_decoder_mitsubishi_v2_deserialize,
    .get_string = subghz_protocol_decoder_mitsubishi_v2_get_string,
};

const SubGhzProtocol subghz_protocol_mitsubishi_v2 = {
    .name = SUBGHZ_PROTOCOL_MITSUBISHI_V2_NAME,
    .type = SubGhzProtocolTypeDynamic,
    .flag = SubGhzProtocolFlag_433 | SubGhzProtocolFlag_FM | SubGhzProtocolFlag_Decodable |
            SubGhzProtocolFlag_Load | SubGhzProtocolFlag_Save,
    .decoder = &subghz_protocol_mitsubishi_v2_decoder,
    .encoder = NULL,
};

// Encoder intentionally omitted: the hop is an AES-class keyed rolling cipher
// (NXP HITAG-AES), so no new valid code can be computed; a captured frame is
// re-transmittable via the firmware's built-in RAW send.
