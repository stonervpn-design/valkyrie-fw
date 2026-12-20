/*
 * BelKorn: a 118-bit rolling code with NO encryption (fully forgeable) used by gate / barrier
 * remotes sold as Korn, BelGate, Furniteh and other rebrands.
 *
 * Ported from KAT (.kara), BSD-3-Clause.
 *   Source: C:\Users\stone\KAT-src\src\protocols\belkorn.rs
 * The KAT source itself cites RogueMaster `lib/subghz/protocols/belkorn.c` (primary, Unleashed
 * origin/420) and FoxFW `lib/subghz/protocols/belkorn.c` + `enc_belkorn.c`; this C file follows
 * the Rust translation faithfully. belkorn.rs line numbers are cited against each law below.
 *
 * Structural template: lib/subghz/protocols/mercedes_v1.c (decoder FSM, encoder get_upload/yield,
 * alloc/free, serialize/deserialize, get_string, SubGhzBlockGeneric usage, custom_btn integration,
 * the three registration structs).
 */

#include "belkorn.h"

#include "../blocks/decoder.h"
#include "../blocks/encoder.h"
#include "../blocks/generic.h"

#include "../blocks/custom_btn_i.h"

#include <string.h>

/* Air format / timings (belkorn.rs:12-18, 91-96). One bit per pulse, mark and space alike:
 * a pulse within TE_DELTA of TE_SHORT is a 0, within TE_DELTA of TE_LONG is a 1. */
#define BELKORN_TE_SHORT    481U
#define BELKORN_TE_LONG     962U
#define BELKORN_TE_DELTA    180U
#define BELKORN_MIN_COUNT_BIT 118U
#define BELKORN_GAP_MIN     2500U /* the LOW that starts a frame (belkorn.rs:16,96) */
#define BELKORN_SYNC        0x801ULL /* top 12 bits (belkorn.rs:20,97) */

/* Frame layout, 118 bits MSB first (belkorn.rs:20-23):
 *   sync 0x801 (12) | serial_hi nibble (4) | serial (32) | L24 low (8) | L24 mid (8) |
 *   L24 high (8) | b3 (8) | b4 (8) | b5 (8) | b6 (8) | c (8) | button (6, one-hot)
 * bits 0..63 -> generic.data, bits 64..117 -> generic.data_2 (right-aligned, low 54 bits).
 * Counter n is 16 bits: c is its low byte; the high byte ("lap") is b6 when c is even (format A)
 * and b5 when c is odd (format B). (belkorn.rs:22-23, 234) */

/* Counter-law constants (belkorn.rs:99-123). */
#define BELKORN_L24_MASK    0xFFFFFFUL
#define BELKORN_STEP_A      0x810UL /* L24 per counter pair, format A */
#define BELKORN_STEP_B      0x1028UL /* L24 per counter pair, format B */
#define BELKORN_WRAP_A      0x1C282CUL /* L24 per counter byte wrap, format A */
#define BELKORN_WRAP_B      0x80800UL /* L24 per b6 wrap, format B */
#define BELKORN_B3_STEP_A   0x10U /* b3 per counter pair, format A */
#define BELKORN_B34_WRAP_B  0x108UL /* (b3,b4) LE per b6 wrap, format B */
#define BELKORN_B6_BIAS     0xBAU /* format B: b6 = c + this */
#define BELKORN_B4_BASE     0x5AU /* format B: b4 at counter 0 */
#define BELKORN_L24_AB      0x0748CCUL /* L24 at counter 0: format B minus format A */
#define BELKORN_B3_AB       0x30U /* b3 at counter 0: format A minus format B */

#define BELKORN_FRAME_REPEAT  3U /* frame copies in one upload (belkorn.rs:122-123) */
#define BELKORN_TX_REPEAT     3U /* encoder.repeat (belkorn.rs:124) */
#define BELKORN_TRAIL_GAP     (BELKORN_TE_SHORT * 16U) /* 7696 us (belkorn.rs:298, test 596) */
#define BELKORN_CNT_BITS      16U
#define BELKORN_BTN_BITS      6U
/* 118 pulses + trailing mark + gap, times FRAME_REPEAT, + slack. */
#define BELKORN_UPLOAD_CAPACITY 512U

typedef enum {
    BelKornDecoderStepReset = 0,
    BelKornDecoderStepData,
} BelKornDecoderStep;

/* The per-remote constants solved back from any frame (belkorn.rs:130-135): the serial's top
 * nibble and format A's L24 and b3 at counter 0. */
typedef struct {
    uint8_t serial_hi;
    uint32_t l24;
    uint8_t b3;
} BelKornOrigin;

typedef struct {
    uint32_t serial;
    uint8_t btn;
    uint16_t n;
    BelKornOrigin origin;
} BelKornFields;

struct SubGhzProtocolDecoderBelKorn {
    SubGhzProtocolDecoderBase base;

    SubGhzBlockDecoder decoder;
    SubGhzBlockGeneric generic;

    /* The first 64 bits, held when count reaches 64 (belkorn.rs:313, 370-372). */
    uint64_t data;
};

struct SubGhzProtocolEncoderBelKorn {
    SubGhzProtocolEncoderBase base;

    SubGhzProtocolBlockEncoder encoder;
    SubGhzBlockGeneric generic;
};

static void belkorn_reset_soft(SubGhzProtocolDecoderBelKorn* instance);
static void belkorn_parse_fields(SubGhzBlockGeneric* instance);

const SubGhzProtocolDecoder subghz_protocol_belkorn_decoder = {
    .alloc = subghz_protocol_decoder_belkorn_alloc,
    .free = subghz_protocol_decoder_belkorn_free,
    .feed = subghz_protocol_decoder_belkorn_feed,
    .reset = subghz_protocol_decoder_belkorn_reset,
    .get_hash_data = subghz_protocol_decoder_belkorn_get_hash_data,
    .serialize = subghz_protocol_decoder_belkorn_serialize,
    .deserialize = subghz_protocol_decoder_belkorn_deserialize,
    .get_string = subghz_protocol_decoder_belkorn_get_string,
};

const SubGhzProtocolEncoder subghz_protocol_belkorn_encoder = {
    .alloc = subghz_protocol_encoder_belkorn_alloc,
    .free = subghz_protocol_encoder_belkorn_free,
    .deserialize = subghz_protocol_encoder_belkorn_deserialize,
    .stop = subghz_protocol_encoder_belkorn_stop,
    .yield = subghz_protocol_encoder_belkorn_yield,
};

const SubGhzProtocol subghz_protocol_belkorn = {
    .name = SUBGHZ_PROTOCOL_BELKORN_NAME,
    .type = SubGhzProtocolTypeDynamic,
    /* Rf::AM / OOK per belkorn.rs:82 (INFO.rf = Rf::AM); flags per task. */
    .flag = SubGhzProtocolFlag_433 | SubGhzProtocolFlag_AM | SubGhzProtocolFlag_Decodable |
            SubGhzProtocolFlag_Load | SubGhzProtocolFlag_Save | SubGhzProtocolFlag_Send,
    .decoder = &subghz_protocol_belkorn_decoder,
    .encoder = &subghz_protocol_belkorn_encoder,
};

static uint32_t belkorn_abs_diff(uint32_t a, uint32_t b) {
    return (a > b) ? (a - b) : (b - a);
}

static bool belkorn_is_power_of_two(uint8_t v) {
    return v != 0 && (v & (uint8_t)(v - 1)) == 0;
}

/* belkorn.rs:137-143 (`belkorn_get`): `len` bits at frame position `pos`, MSB first. Every field
 * lies wholly in `data` (pos+len<=64) or wholly in `data_2`. */
static uint32_t belkorn_get(uint64_t data, uint64_t data_2, uint32_t pos, uint32_t len) {
    uint64_t mask = (len >= 64) ? ~0ULL : ((1ULL << len) - 1ULL);
    uint64_t v;
    if(pos + len <= 64) {
        v = data >> (64U - pos - len);
    } else {
        v = data_2 >> (118U - pos - len);
    }
    return (uint32_t)(v & mask);
}

/* belkorn.rs:145-161 (`belkorn_put`): the frame's two words from its fields. */
static void belkorn_put(
    uint8_t serial_hi,
    uint32_t serial,
    uint32_t l24,
    uint8_t b3,
    uint8_t b4,
    uint8_t b5,
    uint8_t b6,
    uint8_t c,
    uint8_t btn,
    uint64_t* out_data,
    uint64_t* out_data_2) {
    *out_data = (BELKORN_SYNC << 52) | ((uint64_t)(serial_hi & 0xFU) << 48) |
                ((uint64_t)serial << 16) | ((uint64_t)(l24 & 0xFFU) << 8) |
                (uint64_t)((l24 >> 8) & 0xFFU);
    *out_data_2 = ((uint64_t)((l24 >> 16) & 0xFFU) << 46) | ((uint64_t)b3 << 38) |
                  ((uint64_t)b4 << 30) | ((uint64_t)b5 << 22) | ((uint64_t)b6 << 14) |
                  ((uint64_t)c << 6) | (uint64_t)(btn & 0x3FU);
}

/* belkorn.rs:163-167 (`b6_wraps`): format B's b6 is the counter low byte plus a bias, so it wraps
 * once per lap plus once more inside the lap in progress. */
static uint16_t belkorn_b6_wraps(uint16_t n) {
    return (uint16_t)((n >> 8) + (((n & 0xFF) > 0x45U) ? 1U : 0U));
}

/* belkorn.rs:169-187 (`belkorn_jitter`): format B's periodic L24 offset, additive over the set
 * bits of the counter's high byte, each gated by one bit of the low byte. */
static uint32_t belkorn_jitter(uint8_t lap, uint8_t c) {
    /* C: (uint16_t)((c >> 1) - 3), negative for c < 6 (belkorn.rs:172-173). */
    uint16_t v = (uint16_t)((int32_t)(c >> 1) - 3);
    uint32_t jitter = (uint32_t)lap << 21;
    for(uint32_t i = 0; i < 8; i++) {
        if(((lap >> i) & 1U) == 0) continue;
        if(((v >> (i + 1)) & 1U) == 0) {
            jitter += (257UL << (5 + i));
        }
        if(i != 0 && (((v >> (i - 1)) & 1U) == 0)) {
            jitter += (1UL << (3 + i));
        }
    }
    return jitter;
}

/* belkorn.rs:189-212 (`make_frame`): the frame of press `n` of the remote `origin`. */
static void belkorn_make_frame(
    const BelKornOrigin* origin,
    uint32_t serial,
    uint16_t n,
    uint8_t btn,
    uint64_t* out_data,
    uint64_t* out_data_2) {
    uint8_t c = (uint8_t)n;
    uint8_t lap = (uint8_t)(n >> 8);
    uint32_t k = (uint32_t)(n >> 1);

    if(c & 1U) {
        uint16_t wraps = belkorn_b6_wraps(n);
        uint32_t l24 = (origin->l24 + BELKORN_L24_AB + k * BELKORN_STEP_B -
                        (uint32_t)wraps * BELKORN_WRAP_B + belkorn_jitter(lap, c)) &
                       BELKORN_L24_MASK;
        uint16_t b34 = (uint16_t)(
            (((uint16_t)BELKORN_B4_BASE << 8) |
             (uint16_t)(uint8_t)(origin->b3 - BELKORN_B3_AB)) +
            (uint16_t)((uint32_t)wraps * BELKORN_B34_WRAP_B));
        belkorn_put(
            origin->serial_hi,
            serial,
            l24,
            (uint8_t)b34,
            (uint8_t)(b34 >> 8),
            lap,
            (uint8_t)(c + BELKORN_B6_BIAS),
            c,
            btn,
            out_data,
            out_data_2);
    } else {
        uint32_t l24 =
            (origin->l24 + k * BELKORN_STEP_A + (uint32_t)lap * BELKORN_WRAP_A) & BELKORN_L24_MASK;
        uint8_t b3 = (uint8_t)(origin->b3 + (uint8_t)(k * BELKORN_B3_STEP_A));
        belkorn_put(origin->serial_hi, serial, l24, b3, c, lap, lap, c, btn, out_data, out_data_2);
    }
}

/* belkorn.rs:224-255 (`analyze`): serial, button, press counter, and the remote's origin solved
 * back from a frame. One capture is enough to make the next press. */
static void belkorn_analyze(uint64_t data, uint64_t data_2, BelKornFields* out) {
    uint8_t serial_hi = (uint8_t)belkorn_get(data, data_2, 12, 4);
    uint32_t serial = belkorn_get(data, data_2, 16, 32);
    uint8_t btn = (uint8_t)belkorn_get(data, data_2, 112, 6);
    uint32_t l24 = belkorn_get(data, data_2, 48, 8) | (belkorn_get(data, data_2, 56, 8) << 8) |
                   (belkorn_get(data, data_2, 64, 8) << 16);
    uint8_t b3 = (uint8_t)belkorn_get(data, data_2, 72, 8);
    uint8_t b4 = (uint8_t)belkorn_get(data, data_2, 80, 8);
    uint8_t b5 = (uint8_t)belkorn_get(data, data_2, 88, 8);
    uint8_t b6 = (uint8_t)belkorn_get(data, data_2, 96, 8);
    uint8_t c = (uint8_t)belkorn_get(data, data_2, 104, 8);

    uint16_t n = (uint16_t)(((uint16_t)((c & 1U) ? b5 : b6) << 8) | (uint16_t)c);
    uint32_t k = (uint32_t)(n >> 1);
    uint8_t lap = (uint8_t)(n >> 8);

    BelKornOrigin origin;
    origin.serial_hi = serial_hi;
    if(c & 1U) {
        uint16_t wraps = belkorn_b6_wraps(n);
        origin.l24 = (l24 - k * BELKORN_STEP_B + (uint32_t)wraps * BELKORN_WRAP_B -
                      belkorn_jitter(lap, c) - BELKORN_L24_AB) &
                     BELKORN_L24_MASK;
        uint32_t b34 = (uint32_t)b3 | ((uint32_t)b4 << 8);
        origin.b3 =
            (uint8_t)((uint8_t)(b34 - (uint32_t)wraps * BELKORN_B34_WRAP_B) + BELKORN_B3_AB);
    } else {
        origin.l24 = (l24 - k * BELKORN_STEP_A - (uint32_t)lap * BELKORN_WRAP_A) & BELKORN_L24_MASK;
        origin.b3 = (uint8_t)(b3 - (uint8_t)(k * BELKORN_B3_STEP_A));
    }

    out->serial = serial;
    out->btn = btn;
    out->n = n;
    out->origin = origin;
}

/* belkorn.rs:257-261 (`frame_valid`): the sync, and a one-hot button. NO checksum. */
static bool belkorn_frame_valid(uint64_t data, uint64_t data_2) {
    uint8_t btn = (uint8_t)(data_2 & 0x3FU);
    return (data >> 52) == BELKORN_SYNC && belkorn_is_power_of_two(btn);
}

/* belkorn.rs:224-276: fill generic.serial / btn / cnt from the stored frame. */
static void belkorn_parse_fields(SubGhzBlockGeneric* instance) {
    BelKornFields f;
    belkorn_analyze(instance->data, instance->data_2, &f);
    instance->serial = f.serial;
    instance->btn = f.btn;
    instance->cnt = f.n;
    instance->data_count_bit = BELKORN_MIN_COUNT_BIT;
    instance->te = BELKORN_TE_SHORT;
}

/* ---------------- Encoder ---------------- */

/* One-hot 6-bit button field; the fob's button meanings are not documented, so the
 * D-pad selects distinct one-hot codes (Valkyrie map_get is a no-op, map id directly). */
static uint8_t belkorn_get_btn_code(void) {
    switch(subghz_custom_btn_get()) {
    case SUBGHZ_CUSTOM_BTN_UP:
        return 0x01U;
    case SUBGHZ_CUSTOM_BTN_DOWN:
        return 0x02U;
    case SUBGHZ_CUSTOM_BTN_LEFT:
        return 0x04U;
    case SUBGHZ_CUSTOM_BTN_RIGHT:
        return 0x08U;
    default:
        return subghz_custom_btn_get_original();
    }
}

/* belkorn.rs:289-300 (`upload_once`): one copy of the upload = the frame FRAME_REPEAT times, each
 * 118 pulses (HIGH first, TE_SHORT/TE_LONG) + HIGH TE_SHORT + LOW TE_SHORT*16. */
static size_t belkorn_emit_once(LevelDuration* up, size_t i, size_t cap, uint64_t data, uint64_t data_2) {
    for(uint8_t r = 0; r < BELKORN_FRAME_REPEAT; r++) {
        for(uint32_t b = 0; b < BELKORN_MIN_COUNT_BIT; b++) {
            bool set = (b < 64) ? ((data >> (63U - b)) & 1U) : ((data_2 >> (117U - b)) & 1U);
            bool level = ((b & 1U) == 0); /* HIGH on even bit index, LOW on odd (belkorn.rs:16) */
            uint32_t us = set ? BELKORN_TE_LONG : BELKORN_TE_SHORT;
            if(i < cap) up[i++] = level_duration_make(level, us);
        }
        if(i < cap) up[i++] = level_duration_make(true, BELKORN_TE_SHORT); /* trailing mark */
        if(i < cap) up[i++] = level_duration_make(false, BELKORN_TRAIL_GAP); /* gap */
    }
    return i;
}

/* belkorn.rs:389-402 (`encode`): analyse the captured frame, roll the counter +1 (& 0xFFFF; the
 * value is a plaintext counter, so it rolls, it does not replay an opaque hop), pick the requested
 * one-hot button or keep the captured one, and rebuild the frame from the solved origin. */
static bool belkorn_get_upload(SubGhzProtocolEncoderBelKorn* instance) {
    LevelDuration* up = instance->encoder.upload;
    const size_t cap = BELKORN_UPLOAD_CAPACITY;

    BelKornFields f;
    belkorn_analyze(instance->generic.data, instance->generic.data_2, &f);

    if(!subghz_custom_btn_has_original()) {
        subghz_custom_btn_set_original(f.btn);
        subghz_custom_btn_set_max(4);
    }
    /* Button: the requested native code if it is one bit of the 6-bit field (<=0x20), else the
     * captured button (belkorn.rs:394). */
    uint8_t btn = f.btn;
    uint8_t req = belkorn_get_btn_code();
    subghz_block_generic_global_button_override_get(&req);
    if(belkorn_is_power_of_two(req) && req <= 0x20U) {
        btn = req;
    }

    /* Counter: roll +1 like mercedes_v1, or take the UI override absolute value. */
    uint32_t cnt = instance->generic.cnt;
    if(!subghz_block_generic_global_counter_override_get(&cnt)) {
        cnt = (instance->generic.cnt + 1U) & 0xFFFFU; /* belkorn.rs:395 next_counter(n,0xFFFF) */
    }
    uint16_t n = (uint16_t)(cnt & 0xFFFFU);

    uint64_t data, data_2;
    belkorn_make_frame(&f.origin, f.serial, n, btn, &data, &data_2);

    instance->generic.data = data;
    instance->generic.data_2 = data_2;
    instance->generic.btn = btn;
    instance->generic.cnt = n;
    instance->generic.data_count_bit = BELKORN_MIN_COUNT_BIT;

    size_t index = belkorn_emit_once(up, 0, cap, data, data_2);
    instance->encoder.size_upload = index;
    return index > 0 && index < cap;
}

void* subghz_protocol_encoder_belkorn_alloc(SubGhzEnvironment* environment) {
    UNUSED(environment);
    SubGhzProtocolEncoderBelKorn* instance = malloc(sizeof(SubGhzProtocolEncoderBelKorn));
    memset(instance, 0, sizeof(SubGhzProtocolEncoderBelKorn));
    instance->base.protocol = &subghz_protocol_belkorn;
    instance->generic.protocol_name = instance->base.protocol->name;
    instance->encoder.repeat = BELKORN_TX_REPEAT;
    instance->encoder.size_upload = BELKORN_UPLOAD_CAPACITY;
    instance->encoder.upload = malloc(instance->encoder.size_upload * sizeof(LevelDuration));
    instance->encoder.is_running = false;
    return instance;
}

void subghz_protocol_encoder_belkorn_free(void* context) {
    furi_check(context);
    SubGhzProtocolEncoderBelKorn* instance = context;
    free(instance->encoder.upload);
    free(instance);
}

SubGhzProtocolStatus
    subghz_protocol_encoder_belkorn_deserialize(void* context, FlipperFormat* flipper_format) {
    furi_check(context);
    SubGhzProtocolEncoderBelKorn* instance = context;
    SubGhzProtocolStatus ret = subghz_block_generic_deserialize(&instance->generic, flipper_format);
    if(ret != SubGhzProtocolStatusOk) return ret;
    if(instance->generic.data_count_bit != BELKORN_MIN_COUNT_BIT) {
        return SubGhzProtocolStatusErrorValueBitCount;
    }
    belkorn_parse_fields(&instance->generic);
    if(!subghz_custom_btn_has_original()) {
        subghz_custom_btn_set_original(instance->generic.btn);
        subghz_custom_btn_set_max(4);
    }
    flipper_format_read_uint32(flipper_format, "Repeat", (uint32_t*)&instance->encoder.repeat, 1);
    instance->encoder.front = 0;
    if(!belkorn_get_upload(instance)) return SubGhzProtocolStatusErrorEncoderGetUpload;
    instance->encoder.is_running = true;
    return SubGhzProtocolStatusOk;
}

void subghz_protocol_encoder_belkorn_stop(void* context) {
    SubGhzProtocolEncoderBelKorn* instance = context;
    instance->encoder.is_running = false;
    instance->encoder.front = 0;
}

LevelDuration subghz_protocol_encoder_belkorn_yield(void* context) {
    SubGhzProtocolEncoderBelKorn* instance = context;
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

/* ---------------- Decoder ---------------- */

void* subghz_protocol_decoder_belkorn_alloc(SubGhzEnvironment* environment) {
    UNUSED(environment);
    SubGhzProtocolDecoderBelKorn* instance = malloc(sizeof(SubGhzProtocolDecoderBelKorn));
    memset(instance, 0, sizeof(SubGhzProtocolDecoderBelKorn));
    instance->base.protocol = &subghz_protocol_belkorn;
    instance->generic.protocol_name = instance->base.protocol->name;
    belkorn_reset_soft(instance);
    return instance;
}

void subghz_protocol_decoder_belkorn_free(void* context) {
    furi_check(context);
    free(context);
}

static void belkorn_reset_soft(SubGhzProtocolDecoderBelKorn* instance) {
    instance->decoder.parser_step = BelKornDecoderStepReset;
    instance->decoder.decode_data = 0;
    instance->decoder.decode_count_bit = 0;
    instance->data = 0;
}

void subghz_protocol_decoder_belkorn_reset(void* context) {
    furi_check(context);
    belkorn_reset_soft(context);
}

/* belkorn.rs:345-383 (`feed`): a frame starts after a LOW of at least GAP_MIN; bit i must be HIGH
 * when i is even and LOW when odd; the first 64 bits go to `data`, bits 64..117 to `data_2`, and
 * the frame is reported at the 118th bit if it passes frame_valid. A level out of turn, or a pulse
 * in neither window, drops the frame (the breaking pulse never restarts it). */
void subghz_protocol_decoder_belkorn_feed(void* context, bool level, uint32_t duration) {
    furi_check(context);
    SubGhzProtocolDecoderBelKorn* instance = context;

    switch(instance->decoder.parser_step) {
    case BelKornDecoderStepReset:
        if(!level && duration >= BELKORN_GAP_MIN) {
            instance->decoder.decode_data = 0;
            instance->decoder.decode_count_bit = 0;
            instance->decoder.parser_step = BelKornDecoderStepData;
        }
        break;

    case BelKornDecoderStepData: {
        /* Bits alternate mark and space: even index HIGH, odd index LOW. */
        if(level != ((instance->decoder.decode_count_bit & 1U) == 0)) {
            belkorn_reset_soft(instance);
            break;
        }
        uint64_t bit;
        if(belkorn_abs_diff(duration, BELKORN_TE_SHORT) < BELKORN_TE_DELTA) {
            bit = 0;
        } else if(belkorn_abs_diff(duration, BELKORN_TE_LONG) < BELKORN_TE_DELTA) {
            bit = 1;
        } else {
            belkorn_reset_soft(instance);
            break;
        }
        instance->decoder.decode_data = (instance->decoder.decode_data << 1) | bit;
        instance->decoder.decode_count_bit++;
        if(instance->decoder.decode_count_bit == 64) {
            instance->data = instance->decoder.decode_data;
            instance->decoder.decode_data = 0;
        } else if(instance->decoder.decode_count_bit == BELKORN_MIN_COUNT_BIT) {
            instance->decoder.parser_step = BelKornDecoderStepReset;
            uint64_t data_2 = instance->decoder.decode_data;
            if(belkorn_frame_valid(instance->data, data_2)) {
                instance->generic.data = instance->data;
                instance->generic.data_2 = data_2;
                instance->generic.data_count_bit = BELKORN_MIN_COUNT_BIT;
                belkorn_parse_fields(&instance->generic);
                if(!subghz_custom_btn_has_original()) {
                    subghz_custom_btn_set_original(instance->generic.btn);
                    subghz_custom_btn_set_max(4);
                }
                if(instance->base.callback) {
                    instance->base.callback(&instance->base, instance->base.context);
                }
            }
            belkorn_reset_soft(instance);
        }
        break;
    }

    default:
        belkorn_reset_soft(instance);
        break;
    }
}

uint8_t subghz_protocol_decoder_belkorn_get_hash_data(void* context) {
    furi_check(context);
    SubGhzProtocolDecoderBelKorn* instance = context;
    uint64_t mix = instance->generic.data ^ instance->generic.data_2;
    return (uint8_t)(mix ^ (mix >> 8) ^ (mix >> 16) ^ (mix >> 24) ^ (mix >> 32) ^ (mix >> 40));
}

SubGhzProtocolStatus subghz_protocol_decoder_belkorn_serialize(
    void* context,
    FlipperFormat* flipper_format,
    SubGhzRadioPreset* preset) {
    furi_check(context);
    SubGhzProtocolDecoderBelKorn* instance = context;
    return subghz_block_generic_serialize(&instance->generic, flipper_format, preset);
}

SubGhzProtocolStatus
    subghz_protocol_decoder_belkorn_deserialize(void* context, FlipperFormat* flipper_format) {
    furi_check(context);
    SubGhzProtocolDecoderBelKorn* instance = context;
    SubGhzProtocolStatus ret = subghz_block_generic_deserialize(&instance->generic, flipper_format);
    if(ret == SubGhzProtocolStatusOk) {
        if(instance->generic.data_count_bit == BELKORN_MIN_COUNT_BIT) {
            if(!belkorn_frame_valid(instance->generic.data, instance->generic.data_2)) {
                /* belkorn.rs:63-64: a key file whose frame fails the check is not loaded. */
                ret = SubGhzProtocolStatusErrorValueBitCount;
            } else {
                belkorn_parse_fields(&instance->generic);
            }
        } else {
            ret = SubGhzProtocolStatusErrorValueBitCount;
        }
    }
    return ret;
}

void subghz_protocol_decoder_belkorn_get_string(void* context, FuriString* output) {
    furi_check(context);
    SubGhzProtocolDecoderBelKorn* instance = context;
    belkorn_parse_fields(&instance->generic);

    subghz_block_generic_global.btn_is_available = true;
    subghz_block_generic_global.cnt_is_available = true;
    subghz_block_generic_global.btn_length_bit = BELKORN_BTN_BITS;
    subghz_block_generic_global.cnt_length_bit = BELKORN_CNT_BITS;
    subghz_block_generic_global.current_btn = instance->generic.btn;
    subghz_block_generic_global.current_cnt = instance->generic.cnt;
    if(!subghz_custom_btn_has_original()) {
        subghz_custom_btn_set_original(instance->generic.btn);
    }
    subghz_custom_btn_set_max(4);

    /* Preview the pressed D-pad button so the Btn line tracks the one-hot code the encoder
     * would send: Up=0x01 Btn1, Down=0x02 Btn2, Left=0x04 Btn3, Right=0x08 Btn4. */
    uint8_t display_btn = instance->generic.btn;
    switch(subghz_custom_btn_get()) {
    case SUBGHZ_CUSTOM_BTN_UP:
        display_btn = 0x01U;
        break;
    case SUBGHZ_CUSTOM_BTN_DOWN:
        display_btn = 0x02U;
        break;
    case SUBGHZ_CUSTOM_BTN_LEFT:
        display_btn = 0x04U;
        break;
    case SUBGHZ_CUSTOM_BTN_RIGHT:
        display_btn = 0x08U;
        break;
    default:
        break;
    }

    /* belkorn.rs:47-49: serial (low 32 bits), the 6-bit one-hot button, counter n. */
    furi_string_cat_printf(
        output,
        "%s %dbit\r\n"
        "Sn:%01X%08lX\r\n"
        "Btn:%02X Cnt:%04lX",
        instance->generic.protocol_name,
        (int)BELKORN_MIN_COUNT_BIT,
        (unsigned int)(belkorn_get(instance->generic.data, instance->generic.data_2, 12, 4) & 0xFU),
        (unsigned long)instance->generic.serial,
        (unsigned int)display_btn,
        (unsigned long)instance->generic.cnt);
}
