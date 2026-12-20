// Holtek HT680 PWM fixed-code remote for Valkyrie.
//
// Ported from KAT (BSD-3-Clause) src/protocols/ht680.rs (itself a port of rtl_433
// src/devices/ht680.c, Igor Polovnikov). Static fixed code, no checksum. KAT is
// receive-only; Valkyrie adds an in-firmware replay encoder.
//
// Air format (AM / OOK PWM): each symbol is one HIGH pulse followed by a
// complementary LOW keeping a ~1.1 ms period.
//   bit 1 = short HIGH (~260 us) / LOW (~850 us)
//   bit 0 = long  HIGH (~663 us) / LOW (~434 us)
// A frame is 41 symbols: a 5-bit sync 10101 then 36 data bits (18 tri-state pairs).
// Frames repeat behind a ~13 ms reset gap.
//
// Classify (rtl_433): HIGH in 80..=430 us -> 1, 431..=1100 us -> 0, else noise.
// A LOW < 250 us is a demodulator split (keep accumulating the HIGH); a LOW up to
// ~1500 us separates symbols; a LOW over that is the reset gap and ends the frame.
//
// Stored frame = the 36 data bits (generic.data, data_count_bit 36). serial = the
// 20-bit address (data>>16); button = 4-bit pressed bitmap. The sync + the four
// HT680 "always-open" fixed bits are the false-positive defence.

#include "ht680.h"

#include "../blocks/decoder.h"
#include "../blocks/encoder.h"
#include "../blocks/generic.h"

#include <string.h>

#define HT680_FRAME_BITS   41u
#define HT680_DATA_BITS    36u
#define HT680_SYNC         0x15u // 0b10101
#define HT680_BIT1_HIGH_US 260u
#define HT680_BIT1_LOW_US  850u
#define HT680_BIT0_HIGH_US 663u
#define HT680_BIT0_LOW_US  434u
#define HT680_PULSE_MIN    80u
#define HT680_PULSE_SPLIT  430u
#define HT680_PULSE_MAX    1100u
#define HT680_FRAME_END_GAP 1500u
#define HT680_GLITCH_GAP   250u
#define HT680_RESET_GAP_US 13000u
#define HT680_REPEAT_COUNT 10u
#define HT680_UPLOAD_CAPACITY 128u

typedef enum {
    Ht680DecoderStepReset = 0,
    Ht680DecoderStepData,
} Ht680DecoderStep;

struct SubGhzProtocolDecoderHt680 {
    SubGhzProtocolDecoderBase base;
    SubGhzBlockDecoder decoder;
    SubGhzBlockGeneric generic;

    uint64_t acc;
    uint32_t count;
    uint32_t pending_high;
};

struct SubGhzProtocolEncoderHt680 {
    SubGhzProtocolEncoderBase base;
    SubGhzProtocolBlockEncoder encoder;
    SubGhzBlockGeneric generic;
};

static void ht680_reset_soft(SubGhzProtocolDecoderHt680* instance);
static void ht680_parse_fields(SubGhzBlockGeneric* instance);

const SubGhzProtocolDecoder subghz_protocol_ht680_decoder = {
    .alloc = subghz_protocol_decoder_ht680_alloc,
    .free = subghz_protocol_decoder_ht680_free,
    .feed = subghz_protocol_decoder_ht680_feed,
    .reset = subghz_protocol_decoder_ht680_reset,
    .get_hash_data = subghz_protocol_decoder_ht680_get_hash_data,
    .serialize = subghz_protocol_decoder_ht680_serialize,
    .deserialize = subghz_protocol_decoder_ht680_deserialize,
    .get_string = subghz_protocol_decoder_ht680_get_string,
};

const SubGhzProtocolEncoder subghz_protocol_ht680_encoder = {
    .alloc = subghz_protocol_encoder_ht680_alloc,
    .free = subghz_protocol_encoder_ht680_free,
    .deserialize = subghz_protocol_encoder_ht680_deserialize,
    .stop = subghz_protocol_encoder_ht680_stop,
    .yield = subghz_protocol_encoder_ht680_yield,
};

const SubGhzProtocol subghz_protocol_ht680 = {
    .name = SUBGHZ_PROTOCOL_HT680_NAME,
    .type = SubGhzProtocolTypeStatic,
    .flag = SubGhzProtocolFlag_433 | SubGhzProtocolFlag_AM | SubGhzProtocolFlag_Decodable |
            SubGhzProtocolFlag_Load | SubGhzProtocolFlag_Save | SubGhzProtocolFlag_Send,
    .decoder = &subghz_protocol_ht680_decoder,
    .encoder = &subghz_protocol_ht680_encoder,
};

// ---------------------------- helpers ----------------------------

// rtl_433 PWM: short pulse -> 1, long pulse -> 0, out of range -> -1 (noise).
static int ht680_classify(uint32_t duration) {
    if(duration >= HT680_PULSE_MIN && duration <= HT680_PULSE_SPLIT) return 1;
    if(duration > HT680_PULSE_SPLIT && duration <= HT680_PULSE_MAX) return 0;
    return -1;
}

// The HT680 "always-open" fixed bits over the 36-bit payload.
static bool ht680_valid(uint64_t data) {
    uint8_t b1 = (uint8_t)(data >> 20);
    uint8_t b2 = (uint8_t)(data >> 12);
    uint8_t b3 = (uint8_t)(data >> 4);
    uint8_t b4 = (uint8_t)((data & 0xF) << 4);
    return (b1 & 0xF0) == 0xA0 && (b2 & 0x0C) == 0x08 && (b3 & 0x30) == 0x20 &&
           (b4 & 0xF0) == 0xA0;
}

static void ht680_parse_fields(SubGhzBlockGeneric* instance) {
    uint64_t data = instance->data & ((1ULL << HT680_DATA_BITS) - 1);
    instance->serial = (uint32_t)((data >> 16) & 0xFFFFF);
    uint8_t b2 = (uint8_t)(data >> 12);
    uint8_t b3 = (uint8_t)(data >> 4);
    uint8_t btn = (uint8_t)(((b3 & 0x3) == 0x3) ? 1u : 0u);
    btn |= (uint8_t)((((b3 >> 2) & 0x3) == 0x3) ? 2u : 0u);
    btn |= (uint8_t)((((b3 >> 6) & 0x3) == 0x3) ? 4u : 0u);
    btn |= (uint8_t)(((b2 & 0x3) == 0x3) ? 8u : 0u);
    instance->btn = btn;
    instance->data_count_bit = HT680_DATA_BITS;
}

// Returns true if acc holds a valid 41-bit frame (sync + fixed bits).
static bool ht680_frame_ok(uint64_t acc, uint64_t* data_out) {
    if(((acc >> HT680_DATA_BITS) & 0x1F) != HT680_SYNC) return false;
    uint64_t data = acc & ((1ULL << HT680_DATA_BITS) - 1);
    if(!ht680_valid(data)) return false;
    *data_out = data;
    return true;
}

// ---------------------------- encoder ----------------------------

static size_t ht680_emit(LevelDuration* up, size_t i, size_t cap, bool level, uint32_t us) {
    if(i < cap) up[i++] = level_duration_make(level, us);
    return i;
}

static bool ht680_get_upload(SubGhzProtocolEncoderHt680* instance) {
    LevelDuration* up = instance->encoder.upload;
    const size_t cap = HT680_UPLOAD_CAPACITY;
    size_t i = 0;
    uint64_t data = instance->generic.data & ((1ULL << HT680_DATA_BITS) - 1);
    uint64_t acc = ((uint64_t)HT680_SYNC << HT680_DATA_BITS) | data;

    for(int b = (int)HT680_FRAME_BITS - 1; b >= 0; b--) {
        if((acc >> b) & 1) {
            i = ht680_emit(up, i, cap, true, HT680_BIT1_HIGH_US);
            i = ht680_emit(up, i, cap, false, HT680_BIT1_LOW_US);
        } else {
            i = ht680_emit(up, i, cap, true, HT680_BIT0_HIGH_US);
            i = ht680_emit(up, i, cap, false, HT680_BIT0_LOW_US);
        }
    }
    i = ht680_emit(up, i, cap, false, HT680_RESET_GAP_US);

    instance->encoder.size_upload = i;
    return i > 0 && i < cap;
}

void* subghz_protocol_encoder_ht680_alloc(SubGhzEnvironment* environment) {
    UNUSED(environment);
    SubGhzProtocolEncoderHt680* instance = malloc(sizeof(SubGhzProtocolEncoderHt680));
    memset(instance, 0, sizeof(SubGhzProtocolEncoderHt680));
    instance->base.protocol = &subghz_protocol_ht680;
    instance->generic.protocol_name = instance->base.protocol->name;
    instance->encoder.repeat = HT680_REPEAT_COUNT;
    instance->encoder.size_upload = HT680_UPLOAD_CAPACITY;
    instance->encoder.upload = malloc(instance->encoder.size_upload * sizeof(LevelDuration));
    instance->encoder.is_running = false;
    return instance;
}

void subghz_protocol_encoder_ht680_free(void* context) {
    furi_check(context);
    SubGhzProtocolEncoderHt680* instance = context;
    free(instance->encoder.upload);
    free(instance);
}

SubGhzProtocolStatus
    subghz_protocol_encoder_ht680_deserialize(void* context, FlipperFormat* flipper_format) {
    furi_check(context);
    SubGhzProtocolEncoderHt680* instance = context;
    SubGhzProtocolStatus ret = subghz_block_generic_deserialize(&instance->generic, flipper_format);
    if(ret != SubGhzProtocolStatusOk) return ret;
    if(instance->generic.data_count_bit != HT680_DATA_BITS) {
        return SubGhzProtocolStatusErrorValueBitCount;
    }
    ht680_parse_fields(&instance->generic);
    flipper_format_read_uint32(flipper_format, "Repeat", (uint32_t*)&instance->encoder.repeat, 1);
    instance->encoder.front = 0;
    if(!ht680_get_upload(instance)) return SubGhzProtocolStatusErrorEncoderGetUpload;
    instance->encoder.is_running = true;
    return SubGhzProtocolStatusOk;
}

void subghz_protocol_encoder_ht680_stop(void* context) {
    SubGhzProtocolEncoderHt680* instance = context;
    instance->encoder.is_running = false;
    instance->encoder.front = 0;
}

LevelDuration subghz_protocol_encoder_ht680_yield(void* context) {
    SubGhzProtocolEncoderHt680* instance = context;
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

// ---------------------------- decoder ----------------------------

void* subghz_protocol_decoder_ht680_alloc(SubGhzEnvironment* environment) {
    UNUSED(environment);
    SubGhzProtocolDecoderHt680* instance = malloc(sizeof(SubGhzProtocolDecoderHt680));
    memset(instance, 0, sizeof(SubGhzProtocolDecoderHt680));
    instance->base.protocol = &subghz_protocol_ht680;
    instance->generic.protocol_name = instance->base.protocol->name;
    ht680_reset_soft(instance);
    return instance;
}

void subghz_protocol_decoder_ht680_free(void* context) {
    furi_check(context);
    free(context);
}

static void ht680_reset_soft(SubGhzProtocolDecoderHt680* instance) {
    instance->decoder.parser_step = Ht680DecoderStepReset;
    instance->acc = 0;
    instance->count = 0;
    instance->pending_high = 0;
}

void subghz_protocol_decoder_ht680_reset(void* context) {
    furi_check(context);
    ht680_reset_soft(context);
}

// Close the symbol whose HIGH time is accumulated in pending_high.
static void ht680_finish_symbol(SubGhzProtocolDecoderHt680* instance) {
    uint32_t pulse = instance->pending_high;
    instance->pending_high = 0;
    if(pulse == 0) return;
    int bit = ht680_classify(pulse);
    if(bit < 0) {
        instance->acc = 0;
        instance->count = 0;
        return;
    }
    if(instance->count < HT680_FRAME_BITS) {
        instance->acc = (instance->acc << 1) | (uint64_t)bit;
    }
    instance->count++;
}

static void ht680_try_callback(SubGhzProtocolDecoderHt680* instance) {
    uint64_t data = 0;
    if(instance->count == HT680_FRAME_BITS && ht680_frame_ok(instance->acc, &data)) {
        instance->generic.data = data;
        instance->generic.data_count_bit = HT680_DATA_BITS;
        ht680_parse_fields(&instance->generic);
        instance->decoder.decode_data = data;
        instance->decoder.decode_count_bit = HT680_DATA_BITS;
        if(instance->base.callback) {
            instance->base.callback(&instance->base, instance->base.context);
        }
    }
    instance->acc = 0;
    instance->count = 0;
    instance->pending_high = 0;
}

void subghz_protocol_decoder_ht680_feed(void* context, bool level, uint32_t duration) {
    furi_check(context);
    SubGhzProtocolDecoderHt680* instance = context;

    if(level) {
        instance->pending_high += duration;
    } else if(duration < HT680_GLITCH_GAP) {
        // demodulator split: keep accumulating the HIGH
    } else if(duration <= HT680_FRAME_END_GAP) {
        ht680_finish_symbol(instance);
    } else {
        ht680_finish_symbol(instance);
        ht680_try_callback(instance);
    }

    instance->decoder.te_last = duration;
}

uint8_t subghz_protocol_decoder_ht680_get_hash_data(void* context) {
    furi_check(context);
    SubGhzProtocolDecoderHt680* instance = context;
    uint64_t mix = instance->generic.data;
    return (uint8_t)(mix ^ (mix >> 8) ^ (mix >> 16) ^ (mix >> 24) ^ (mix >> 32));
}

SubGhzProtocolStatus subghz_protocol_decoder_ht680_serialize(
    void* context,
    FlipperFormat* flipper_format,
    SubGhzRadioPreset* preset) {
    furi_check(context);
    SubGhzProtocolDecoderHt680* instance = context;
    return subghz_block_generic_serialize(&instance->generic, flipper_format, preset);
}

SubGhzProtocolStatus
    subghz_protocol_decoder_ht680_deserialize(void* context, FlipperFormat* flipper_format) {
    furi_check(context);
    SubGhzProtocolDecoderHt680* instance = context;
    SubGhzProtocolStatus ret = subghz_block_generic_deserialize(&instance->generic, flipper_format);
    if(ret == SubGhzProtocolStatusOk) {
        if(instance->generic.data_count_bit == HT680_DATA_BITS) {
            ht680_parse_fields(&instance->generic);
        } else {
            ret = SubGhzProtocolStatusErrorValueBitCount;
        }
    }
    return ret;
}

void subghz_protocol_decoder_ht680_get_string(void* context, FuriString* output) {
    furi_check(context);
    SubGhzProtocolDecoderHt680* instance = context;
    ht680_parse_fields(&instance->generic);

    uint64_t data = instance->generic.data & ((1ULL << HT680_DATA_BITS) - 1);
    furi_string_cat_printf(
        output,
        "%s 36bit\r\n"
        "Data:%01lX%08lX\r\n"
        "Addr:%05lX Btn:%X",
        instance->generic.protocol_name,
        (unsigned long)(data >> 32),
        (unsigned long)(data & 0xFFFFFFFF),
        (unsigned long)instance->generic.serial,
        instance->generic.btn);
}
