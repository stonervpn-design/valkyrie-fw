/**
 * Opel V1 — Opel Vectra B keyfob (433.92 MHz, OOK, FuriHalSubGhzPresetOok650Async)
 *
 * Physical layer: every symbol is a (low, high) pair, the value is in the pair length
 * (grid of 150us):
 *   preamble : low 300 + high 300   (~600us, long run on the first frame)
 *   sync     : low 600 + high 600   (~1200us)
 *   bit 0    : low 300 + high 300   (~600us)
 *   bit 1    : low 450 + high 450   (~900us)
 * The receiver stretches lows a bit (bit0 ~330/270, bit1 ~480/410), so the decoder
 * only looks at the pair sum (threshold 750us).
 *
 * Burst: 3 identical frames per press, ~51ms apart. The first frame has a long
 * preamble (~57 pairs), the repeats ~1460us low gap + 4 preamble pairs.
 *
 * Frame: 60 bit, MSB first
 *   bits 59..56 : button   0xA = Unlock (open), 0xB = Lock (close)
 *   bits 55..32 : header   24 bit, constant 0x978EFE — identical on both the
 *                 Vectra B and the Astra captures, so this is a fixed Opel/model
 *                 marker (or the only serial seen), used here to reject other
 *                 brands' look-alike OOK frames. Reported as Sn.
 *   bits 31..0  : hop      32 bit rolling, changes on every press
 *
 * Hop analysis (raw_opel_vectra_b, 1 fob, 89 unique presses, time-ordered):
 *   - hop[31:16] takes exactly 16 distinct values across all presses -> the top
 *     half is a 4-bit symbol expanded via a fixed 16-entry code-word table:
 *       0157 1048 64fd 762f 851e 9730 a30c a7b1
 *       b21b b6a2 c1d5 c563 d0c6 d48b e38a f299
 *   - hop[15:0] is different on every press (89/89 unique).
 *   - The 4-bit symbol does NOT run as a counter (it jumps pseudo-randomly), and
 *     consecutive hops differ by ~50% of their bits (XOR popcount ~14-18/32).
 *   => No plain counter / XOR / LFSR obfuscation: the rolling part is a strong
 *      code-hopping cipher (KeeLoq/HCS class) with an unknown key. Not breakable
 *      from these captures, so this stays decode + replay-only (dev).
 */

#include "opel_v1.h"

#include "../blocks/const.h"
#include "../blocks/decoder.h"
#include "../blocks/encoder.h"
#include "../blocks/generic.h"
#include "../blocks/math.h"

#include <furi.h>
#include <furi_hal.h>

#define TAG "SubGhzProtocolOpelV1"

#define OPEL_V1_FRAME_BITS  60
#define OPEL_V1_TE          150  // timing grid
#define OPEL_V1_BIT_SPLIT   750  // pair sum: below = 0, above = 1
#define OPEL_V1_BIT_MAX     1050 // pair sum above this is not a data bit
#define OPEL_V1_PRE_MIN     3    // preamble pairs required before sync
#define OPEL_V1_GAP_MIN     1000 // low that ends a frame
#define OPEL_V1_PRE_TX      12   // encoder: preamble pairs per frame
#define OPEL_V1_GAP_TX      2000 // encoder: gap after each frame
#define OPEL_V1_BURSTS      3    // encoder: frame repeats
#define OPEL_V1_BTN_UNLOCK  0xA
#define OPEL_V1_BTN_LOCK    0xB
#define OPEL_V1_HEADER      0x978EFE // fixed 24-bit marker (bits 55..32)

static const SubGhzBlockConst subghz_protocol_opel_v1_const = {
    .te_short = OPEL_V1_TE * 2,
    .te_long = OPEL_V1_TE * 3,
    .te_delta = 150,
    .min_count_bit_for_found = OPEL_V1_FRAME_BITS,
};

typedef enum {
    OpelV1DecoderStepPreamble = 0,
    OpelV1DecoderStepData,
} OpelV1DecoderStep;

// ============================================================================
// DATA STRUCTURES
// ============================================================================

struct SubGhzProtocolDecoderOpelV1 {
    SubGhzProtocolDecoderBase base;
    SubGhzBlockDecoder decoder;
    SubGhzBlockGeneric generic;

    uint16_t pre_count;
    uint64_t last_data; // de-dup repeated frames within one press
};

struct SubGhzProtocolEncoderOpelV1 {
    SubGhzProtocolEncoderBase base;
    SubGhzProtocolBlockEncoder encoder;
    SubGhzBlockGeneric generic;
};

// ============================================================================
// PROTOCOL DEFINITION
// ============================================================================

const SubGhzProtocolDecoder subghz_protocol_opel_v1_decoder = {
    .alloc = subghz_protocol_decoder_opel_v1_alloc,
    .free = subghz_protocol_decoder_opel_v1_free,
    .feed = subghz_protocol_decoder_opel_v1_feed,
    .reset = subghz_protocol_decoder_opel_v1_reset,
    .get_hash_data = subghz_protocol_decoder_opel_v1_get_hash_data,
    .serialize = subghz_protocol_decoder_opel_v1_serialize,
    .deserialize = subghz_protocol_decoder_opel_v1_deserialize,
    .get_string = subghz_protocol_decoder_opel_v1_get_string,
};

const SubGhzProtocolEncoder subghz_protocol_opel_v1_encoder = {
    .alloc = subghz_protocol_encoder_opel_v1_alloc,
    .free = subghz_protocol_encoder_opel_v1_free,
    .deserialize = subghz_protocol_encoder_opel_v1_deserialize,
    .stop = subghz_protocol_encoder_opel_v1_stop,
    .yield = subghz_protocol_encoder_opel_v1_yield,
};

const SubGhzProtocol subghz_protocol_opel_v1 = {
    .name = SUBGHZ_PROTOCOL_OPEL_V1_NAME,
    .type = SubGhzProtocolTypeDynamic,
    .flag = SubGhzProtocolFlag_433 | SubGhzProtocolFlag_AM | SubGhzProtocolFlag_Decodable |
            SubGhzProtocolFlag_Load | SubGhzProtocolFlag_Save | SubGhzProtocolFlag_Send,
    .decoder = &subghz_protocol_opel_v1_decoder,
    .encoder = &subghz_protocol_opel_v1_encoder,
};

// ============================================================================
// HELPERS
// ============================================================================

static void opel_v1_parse(SubGhzBlockGeneric* generic) {
    generic->btn = (uint8_t)((generic->data >> 56) & 0xF);
    generic->serial = (uint32_t)((generic->data >> 32) & 0xFFFFFF);
    generic->cnt = 0; // no cleartext counter
}

static const char* opel_v1_btn_name(uint8_t btn) {
    switch(btn) {
    case OPEL_V1_BTN_UNLOCK:
        return "Unlock";
    case OPEL_V1_BTN_LOCK:
        return "Lock";
    default:
        return "Unknown";
    }
}

// ============================================================================
// DECODER
// ============================================================================

void* subghz_protocol_decoder_opel_v1_alloc(SubGhzEnvironment* environment) {
    UNUSED(environment);
    SubGhzProtocolDecoderOpelV1* instance = malloc(sizeof(SubGhzProtocolDecoderOpelV1));
    instance->base.protocol = &subghz_protocol_opel_v1;
    instance->generic.protocol_name = instance->base.protocol->name;
    subghz_protocol_decoder_opel_v1_reset(instance);
    return instance;
}

void subghz_protocol_decoder_opel_v1_free(void* context) {
    furi_assert(context);
    free(context);
}

void subghz_protocol_decoder_opel_v1_reset(void* context) {
    furi_assert(context);
    SubGhzProtocolDecoderOpelV1* instance = context;
    instance->decoder.parser_step = OpelV1DecoderStepPreamble;
    instance->decoder.decode_data = 0;
    instance->decoder.decode_count_bit = 0;
    instance->decoder.te_last = 0;
    instance->pre_count = 0;
    instance->last_data = 0;
}

static void opel_v1_emit(SubGhzProtocolDecoderOpelV1* instance) {
    uint64_t data = instance->decoder.decode_data;

    // Reject look-alike OOK frames from other brands: header must match and the
    // button nibble must be one of the two fob buttons.
    if(((data >> 32) & 0xFFFFFF) != OPEL_V1_HEADER) return;
    uint8_t btn = (uint8_t)((data >> 56) & 0xF);
    if(btn != OPEL_V1_BTN_UNLOCK && btn != OPEL_V1_BTN_LOCK) return;

    if(data == instance->last_data) return; // suppress repeats of same press
    instance->last_data = data;

    instance->generic.data = data;
    instance->generic.data_count_bit = OPEL_V1_FRAME_BITS;
    opel_v1_parse(&instance->generic);

    FURI_LOG_D(TAG, "Decoded frame %015llX", (unsigned long long)data);

    if(instance->base.callback) {
        instance->base.callback(&instance->base, instance->base.context);
    }
}

void subghz_protocol_decoder_opel_v1_feed(void* context, bool level, uint32_t duration) {
    furi_assert(context);
    SubGhzProtocolDecoderOpelV1* instance = context;

    if(!level) {
        if(instance->decoder.parser_step == OpelV1DecoderStepData) {
            if(instance->decoder.decode_count_bit == OPEL_V1_FRAME_BITS) {
                if(duration >= OPEL_V1_GAP_MIN) opel_v1_emit(instance);
                instance->decoder.parser_step = OpelV1DecoderStepPreamble;
                instance->pre_count = 0;
            } else if(duration > 650) {
                instance->decoder.parser_step = OpelV1DecoderStepPreamble;
                instance->pre_count = 0;
            }
        }
        instance->decoder.te_last = duration;
        return;
    }

    // A high closes a (low, high) pair.
    uint32_t lo = instance->decoder.te_last;
    uint32_t hi = duration;
    uint32_t sum = lo + hi;
    instance->decoder.te_last = 0;

    switch(instance->decoder.parser_step) {
    case OpelV1DecoderStepPreamble:
        if(lo >= 150 && lo <= 500 && hi >= 150 && hi <= 450 && sum >= 450 && sum <= 800) {
            if(instance->pre_count < 0xFFFF) instance->pre_count++;
        } else if(
            instance->pre_count >= OPEL_V1_PRE_MIN && lo >= 520 && lo <= 850 && hi >= 470 &&
            hi <= 750 && sum >= 1030 && sum <= 1450) {
            // Sync
            instance->decoder.parser_step = OpelV1DecoderStepData;
            instance->decoder.decode_data = 0;
            instance->decoder.decode_count_bit = 0;
            instance->pre_count = 0;
        } else {
            instance->pre_count = 0;
        }
        break;

    case OpelV1DecoderStepData:
        if(instance->decoder.decode_count_bit >= OPEL_V1_FRAME_BITS || lo < 150 || hi < 150 ||
           hi > 600 || sum > OPEL_V1_BIT_MAX) {
            instance->decoder.parser_step = OpelV1DecoderStepPreamble;
            instance->pre_count = 0;
            break;
        }
        subghz_protocol_blocks_add_bit(&instance->decoder, sum > OPEL_V1_BIT_SPLIT ? 1 : 0);
        break;
    }
}

// ============================================================================
// HASH
// ============================================================================

uint8_t subghz_protocol_decoder_opel_v1_get_hash_data(void* context) {
    furi_assert(context);
    SubGhzProtocolDecoderOpelV1* instance = context;
    return subghz_protocol_blocks_get_hash_data(
        &instance->decoder, (instance->decoder.decode_count_bit / 8) + 1);
}

// ============================================================================
// SERIALIZATION
// ============================================================================

SubGhzProtocolStatus subghz_protocol_decoder_opel_v1_serialize(
    void* context,
    FlipperFormat* flipper_format,
    SubGhzRadioPreset* preset) {
    furi_assert(context);
    SubGhzProtocolDecoderOpelV1* instance = context;
    return subghz_block_generic_serialize(&instance->generic, flipper_format, preset);
}

SubGhzProtocolStatus
    subghz_protocol_decoder_opel_v1_deserialize(void* context, FlipperFormat* flipper_format) {
    furi_assert(context);
    SubGhzProtocolDecoderOpelV1* instance = context;

    SubGhzProtocolStatus ret = subghz_block_generic_deserialize_check_count_bit(
        &instance->generic, flipper_format, subghz_protocol_opel_v1_const.min_count_bit_for_found);
    if(ret != SubGhzProtocolStatusOk) return ret;

    instance->generic.protocol_name = instance->base.protocol->name;
    opel_v1_parse(&instance->generic);
    return SubGhzProtocolStatusOk;
}

// ============================================================================
// DISPLAY
// ============================================================================

void subghz_protocol_decoder_opel_v1_get_string(void* context, FuriString* output) {
    furi_assert(context);
    SubGhzProtocolDecoderOpelV1* instance = context;

    opel_v1_parse(&instance->generic);

    furi_string_cat_printf(
        output,
        "%s %dbit\r\n"
        "Key:%015llX\r\n"
        "Sn:%06lX Btn:%X [%s]\r\n"
        "Hop:%08lX",
        instance->generic.protocol_name,
        instance->generic.data_count_bit,
        (unsigned long long)instance->generic.data,
        (unsigned long)instance->generic.serial,
        instance->generic.btn,
        opel_v1_btn_name(instance->generic.btn),
        (unsigned long)(instance->generic.data & 0xFFFFFFFF));
}

// ============================================================================
// ENCODER (replay — emits the stored 60-bit frame)
// ============================================================================

void* subghz_protocol_encoder_opel_v1_alloc(SubGhzEnvironment* environment) {
    UNUSED(environment);
    SubGhzProtocolEncoderOpelV1* instance = malloc(sizeof(SubGhzProtocolEncoderOpelV1));
    instance->base.protocol = &subghz_protocol_opel_v1;
    instance->generic.protocol_name = instance->base.protocol->name;

    instance->encoder.repeat = OPEL_V1_BURSTS;
    instance->encoder.size_upload = 256;
    instance->encoder.upload = malloc(instance->encoder.size_upload * sizeof(LevelDuration));
    instance->encoder.is_running = false;
    return instance;
}

void subghz_protocol_encoder_opel_v1_free(void* context) {
    furi_assert(context);
    SubGhzProtocolEncoderOpelV1* instance = context;
    free(instance->encoder.upload);
    free(instance);
}

/**
 * One frame: [high 300] [11 x (low 300, high 300)] [low 600, high 600]
 *            [60 bit pairs] [low 2000 gap].
 * The leading high pairs with the previous frame's gap, so on repeat the decoder
 * sees gap + preamble like on the original repeats.
 */
static void opel_v1_build_upload(SubGhzProtocolEncoderOpelV1* instance) {
    furi_assert(instance);
    size_t idx = 0;
    LevelDuration* up = instance->encoder.upload;

    up[idx++] = level_duration_make(true, OPEL_V1_TE * 2);
    for(int i = 1; i < OPEL_V1_PRE_TX; i++) {
        up[idx++] = level_duration_make(false, OPEL_V1_TE * 2);
        up[idx++] = level_duration_make(true, OPEL_V1_TE * 2);
    }

    up[idx++] = level_duration_make(false, OPEL_V1_TE * 4);
    up[idx++] = level_duration_make(true, OPEL_V1_TE * 4);

    for(int b = OPEL_V1_FRAME_BITS - 1; b >= 0; b--) {
        uint32_t te = ((instance->generic.data >> b) & 1) ? OPEL_V1_TE * 3 : OPEL_V1_TE * 2;
        up[idx++] = level_duration_make(false, te);
        up[idx++] = level_duration_make(true, te);
    }

    up[idx++] = level_duration_make(false, OPEL_V1_GAP_TX);
    instance->encoder.size_upload = idx;
}

SubGhzProtocolStatus
    subghz_protocol_encoder_opel_v1_deserialize(void* context, FlipperFormat* flipper_format) {
    furi_assert(context);
    SubGhzProtocolEncoderOpelV1* instance = context;
    SubGhzProtocolStatus res = SubGhzProtocolStatusError;

    do {
        if(subghz_block_generic_deserialize_check_count_bit(
               &instance->generic,
               flipper_format,
               subghz_protocol_opel_v1_const.min_count_bit_for_found) != SubGhzProtocolStatusOk) {
            break;
        }

        flipper_format_read_uint32(
            flipper_format, "Repeat", (uint32_t*)&instance->encoder.repeat, 1);

        opel_v1_build_upload(instance);
        instance->encoder.front = 0;
        instance->encoder.is_running = true;
        res = SubGhzProtocolStatusOk;
    } while(false);

    return res;
}

void subghz_protocol_encoder_opel_v1_stop(void* context) {
    SubGhzProtocolEncoderOpelV1* instance = context;
    instance->encoder.is_running = false;
}

LevelDuration subghz_protocol_encoder_opel_v1_yield(void* context) {
    SubGhzProtocolEncoderOpelV1* instance = context;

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
