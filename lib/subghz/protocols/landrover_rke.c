// Land Rover RKE Sub-GHz protocol for Valkyrie.
//
// Air format from the Flipper-ARF / Pandora DXL 5000 lineage (D4C1-Labs) and
// cross-checked against KAT (.kara, BSD-3-Clause) src/protocols/land_rover_rke.rs:
//   OOK PWM, 1000us bit. Preamble 20x (400us high / 600us low), sync 400us high /
//   9600us low, then 66 data bits MSB-first, 4 repeats, 12000us gap between.
//   bit1 = 700/300, bit0 = 300/700 (high/low us), 20% tolerance.
//   Frame (air order, index 0 = first on air / MSB):
//     [0..31]  hop_code (32, rolling KeeLoq-style = encrypted, replay only)
//     [32..55] serial   (24)
//     [56..59] button   (4): 1=Lock 2=Unlock 4=Boot 8=Panic
//     [60..63] func      (4)
//     [64..65] status    (2)
// The hop is encrypted, so the encoder REPLAYS the captured frame (no counter roll).

#include "landrover_rke.h"

#include "../blocks/decoder.h"
#include "../blocks/encoder.h"
#include "../blocks/generic.h"

#include <string.h>

#define LR_PREAMBLE_HIGH_US 400u
#define LR_PREAMBLE_LOW_US  600u
#define LR_PREAMBLE_COUNT   20u
#define LR_SYNC_HIGH_US     400u
#define LR_SYNC_LOW_US      9600u
#define LR_BIT1_HIGH_US     700u
#define LR_BIT1_LOW_US      300u
#define LR_BIT0_HIGH_US     300u
#define LR_BIT0_LOW_US      700u
#define LR_REPEAT_GAP_US    12000u
#define LR_REPEAT_COUNT     4u
#define LR_TOL_PCT          20
#define LR_FRAME_BITS       66u
#define LR_UPLOAD_CAPACITY  512u

typedef enum {
    LandRoverRkeDecoderStepReset = 0,
    LandRoverRkeDecoderStepData,
} LandRoverRkeDecoderStep;

struct SubGhzProtocolDecoderLandRoverRke {
    SubGhzProtocolDecoderBase base;
    SubGhzBlockDecoder decoder;
    SubGhzBlockGeneric generic;

    uint64_t hi;
    uint64_t lo;
    uint8_t nbits;
    uint32_t last_high;
    bool have_high;
};

struct SubGhzProtocolEncoderLandRoverRke {
    SubGhzProtocolEncoderBase base;
    SubGhzProtocolBlockEncoder encoder;
    SubGhzBlockGeneric generic;
};

static void lr_rke_reset_soft(SubGhzProtocolDecoderLandRoverRke* instance);
static void lr_rke_parse_fields(SubGhzBlockGeneric* instance);

const SubGhzProtocolDecoder subghz_protocol_land_rover_rke_decoder = {
    .alloc = subghz_protocol_decoder_land_rover_rke_alloc,
    .free = subghz_protocol_decoder_land_rover_rke_free,
    .feed = subghz_protocol_decoder_land_rover_rke_feed,
    .reset = subghz_protocol_decoder_land_rover_rke_reset,
    .get_hash_data = subghz_protocol_decoder_land_rover_rke_get_hash_data,
    .serialize = subghz_protocol_decoder_land_rover_rke_serialize,
    .deserialize = subghz_protocol_decoder_land_rover_rke_deserialize,
    .get_string = subghz_protocol_decoder_land_rover_rke_get_string,
};

const SubGhzProtocolEncoder subghz_protocol_land_rover_rke_encoder = {
    .alloc = subghz_protocol_encoder_land_rover_rke_alloc,
    .free = subghz_protocol_encoder_land_rover_rke_free,
    .deserialize = subghz_protocol_encoder_land_rover_rke_deserialize,
    .stop = subghz_protocol_encoder_land_rover_rke_stop,
    .yield = subghz_protocol_encoder_land_rover_rke_yield,
};

const SubGhzProtocol subghz_protocol_land_rover_rke = {
    .name = SUBGHZ_PROTOCOL_LAND_ROVER_RKE_NAME,
    .type = SubGhzProtocolTypeDynamic,
    .flag = SubGhzProtocolFlag_433 | SubGhzProtocolFlag_315 | SubGhzProtocolFlag_AM |
            SubGhzProtocolFlag_Decodable | SubGhzProtocolFlag_Load | SubGhzProtocolFlag_Save |
            SubGhzProtocolFlag_Send,
    .decoder = &subghz_protocol_land_rover_rke_decoder,
    .encoder = &subghz_protocol_land_rover_rke_encoder,
};

// ---- bit helpers (index 0 = first on air / MSB; hi=air[0..63], lo top=air[64..65]) ----

static bool lr_rke_get_bit(uint64_t hi, uint64_t lo, uint8_t i) {
    if(i < 64) return (hi >> (63U - i)) & 1U;
    return (lo >> (63U - (i - 64U))) & 1U;
}

static void lr_rke_set_bit(uint64_t* hi, uint64_t* lo, uint8_t i, bool value) {
    if(i < 64) {
        uint64_t mask = 1ULL << (63U - i);
        if(value)
            *hi |= mask;
        else
            *hi &= ~mask;
    } else {
        uint64_t mask = 1ULL << (63U - (i - 64U));
        if(value)
            *lo |= mask;
        else
            *lo &= ~mask;
    }
}

static uint32_t lr_rke_bits(uint64_t hi, uint64_t lo, uint8_t start, uint8_t len) {
    uint32_t value = 0;
    for(uint8_t i = 0; i < len; i++) {
        value = (value << 1) | (lr_rke_get_bit(hi, lo, (uint8_t)(start + i)) ? 1U : 0U);
    }
    return value;
}

static bool lr_rke_in_range(uint32_t measured_us, uint32_t ref_us) {
    int32_t diff = (int32_t)measured_us - (int32_t)ref_us;
    if(diff < 0) diff = -diff;
    return (diff * 100) <= ((int32_t)ref_us * LR_TOL_PCT);
}

static const char* lr_rke_btn_name(uint8_t btn) {
    switch(btn) {
    case 0x1:
        return "Lock";
    case 0x2:
        return "Unlock";
    case 0x4:
        return "Boot";
    case 0x8:
        return "Panic";
    default:
        return "?";
    }
}

static void lr_rke_parse_fields(SubGhzBlockGeneric* instance) {
    const uint64_t hi = instance->data;
    const uint64_t lo = instance->data_2;
    instance->data_3 = lr_rke_bits(hi, lo, 0, 32); // hop_code
    instance->serial = lr_rke_bits(hi, lo, 32, 24);
    instance->btn = (uint8_t)lr_rke_bits(hi, lo, 56, 4);
    instance->cnt = lr_rke_bits(hi, lo, 60, 6); // func(4) + status(2), shown as extra
    instance->data_count_bit = LR_FRAME_BITS;
}

// ---------------------------- encoder ----------------------------

static size_t lr_rke_emit(LevelDuration* up, size_t i, size_t cap, bool level, uint32_t us) {
    if(i < cap) up[i++] = level_duration_make(level, us);
    return i;
}

static bool lr_rke_get_upload(SubGhzProtocolEncoderLandRoverRke* instance) {
    LevelDuration* up = instance->encoder.upload;
    const size_t cap = LR_UPLOAD_CAPACITY;
    size_t i = 0;
    const uint64_t hi = instance->generic.data;
    const uint64_t lo = instance->generic.data_2;

    for(uint8_t p = 0; p < LR_PREAMBLE_COUNT; p++) {
        i = lr_rke_emit(up, i, cap, true, LR_PREAMBLE_HIGH_US);
        i = lr_rke_emit(up, i, cap, false, LR_PREAMBLE_LOW_US);
    }
    i = lr_rke_emit(up, i, cap, true, LR_SYNC_HIGH_US);
    i = lr_rke_emit(up, i, cap, false, LR_SYNC_LOW_US);
    for(uint8_t b = 0; b < LR_FRAME_BITS; b++) {
        if(lr_rke_get_bit(hi, lo, b)) {
            i = lr_rke_emit(up, i, cap, true, LR_BIT1_HIGH_US);
            i = lr_rke_emit(up, i, cap, false, LR_BIT1_LOW_US);
        } else {
            i = lr_rke_emit(up, i, cap, true, LR_BIT0_HIGH_US);
            i = lr_rke_emit(up, i, cap, false, LR_BIT0_LOW_US);
        }
    }
    i = lr_rke_emit(up, i, cap, false, LR_REPEAT_GAP_US);

    instance->encoder.size_upload = i;
    return i > 0 && i < cap;
}

void* subghz_protocol_encoder_land_rover_rke_alloc(SubGhzEnvironment* environment) {
    UNUSED(environment);
    SubGhzProtocolEncoderLandRoverRke* instance =
        malloc(sizeof(SubGhzProtocolEncoderLandRoverRke));
    memset(instance, 0, sizeof(SubGhzProtocolEncoderLandRoverRke));
    instance->base.protocol = &subghz_protocol_land_rover_rke;
    instance->generic.protocol_name = instance->base.protocol->name;
    instance->encoder.repeat = LR_REPEAT_COUNT;
    instance->encoder.size_upload = LR_UPLOAD_CAPACITY;
    instance->encoder.upload = malloc(instance->encoder.size_upload * sizeof(LevelDuration));
    instance->encoder.is_running = false;
    return instance;
}

void subghz_protocol_encoder_land_rover_rke_free(void* context) {
    furi_check(context);
    SubGhzProtocolEncoderLandRoverRke* instance = context;
    free(instance->encoder.upload);
    free(instance);
}

SubGhzProtocolStatus subghz_protocol_encoder_land_rover_rke_deserialize(
    void* context,
    FlipperFormat* flipper_format) {
    furi_check(context);
    SubGhzProtocolEncoderLandRoverRke* instance = context;
    SubGhzProtocolStatus ret = subghz_block_generic_deserialize(&instance->generic, flipper_format);
    if(ret != SubGhzProtocolStatusOk) return ret;
    if(instance->generic.data_count_bit != LR_FRAME_BITS) {
        return SubGhzProtocolStatusErrorValueBitCount;
    }
    lr_rke_parse_fields(&instance->generic);
    flipper_format_read_uint32(flipper_format, "Repeat", (uint32_t*)&instance->encoder.repeat, 1);
    instance->encoder.front = 0;
    if(!lr_rke_get_upload(instance)) return SubGhzProtocolStatusErrorEncoderGetUpload;
    instance->encoder.is_running = true;
    return SubGhzProtocolStatusOk;
}

void subghz_protocol_encoder_land_rover_rke_stop(void* context) {
    SubGhzProtocolEncoderLandRoverRke* instance = context;
    instance->encoder.is_running = false;
    instance->encoder.front = 0;
}

LevelDuration subghz_protocol_encoder_land_rover_rke_yield(void* context) {
    SubGhzProtocolEncoderLandRoverRke* instance = context;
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

void* subghz_protocol_decoder_land_rover_rke_alloc(SubGhzEnvironment* environment) {
    UNUSED(environment);
    SubGhzProtocolDecoderLandRoverRke* instance =
        malloc(sizeof(SubGhzProtocolDecoderLandRoverRke));
    memset(instance, 0, sizeof(SubGhzProtocolDecoderLandRoverRke));
    instance->base.protocol = &subghz_protocol_land_rover_rke;
    instance->generic.protocol_name = instance->base.protocol->name;
    lr_rke_reset_soft(instance);
    return instance;
}

void subghz_protocol_decoder_land_rover_rke_free(void* context) {
    furi_check(context);
    free(context);
}

static void lr_rke_reset_soft(SubGhzProtocolDecoderLandRoverRke* instance) {
    instance->decoder.parser_step = LandRoverRkeDecoderStepReset;
    instance->hi = 0;
    instance->lo = 0;
    instance->nbits = 0;
    instance->last_high = 0;
    instance->have_high = false;
}

void subghz_protocol_decoder_land_rover_rke_reset(void* context) {
    furi_check(context);
    lr_rke_reset_soft(context);
}

static void lr_rke_try_callback(SubGhzProtocolDecoderLandRoverRke* instance) {
    instance->generic.data = instance->hi;
    instance->generic.data_2 = instance->lo;
    instance->generic.data_count_bit = LR_FRAME_BITS;
    lr_rke_parse_fields(&instance->generic);
    if(instance->base.callback) {
        instance->base.callback(&instance->base, instance->base.context);
    }
    lr_rke_reset_soft(instance);
}

void subghz_protocol_decoder_land_rover_rke_feed(void* context, bool level, uint32_t duration) {
    furi_check(context);
    SubGhzProtocolDecoderLandRoverRke* instance = context;

    switch(instance->decoder.parser_step) {
    case LandRoverRkeDecoderStepReset:
        if(level) {
            instance->last_high = duration;
            instance->have_high = true;
        } else if(
            instance->have_high && lr_rke_in_range(instance->last_high, LR_SYNC_HIGH_US) &&
            lr_rke_in_range(duration, LR_SYNC_LOW_US)) {
            // sync found
            instance->decoder.parser_step = LandRoverRkeDecoderStepData;
            instance->hi = 0;
            instance->lo = 0;
            instance->nbits = 0;
            instance->have_high = false;
        } else {
            instance->have_high = false;
        }
        break;

    case LandRoverRkeDecoderStepData:
        if(level) {
            instance->last_high = duration;
            instance->have_high = true;
        } else if(instance->have_high) {
            instance->have_high = false;
            bool bit;
            if(lr_rke_in_range(instance->last_high, LR_BIT1_HIGH_US) &&
               lr_rke_in_range(duration, LR_BIT1_LOW_US)) {
                bit = true;
            } else if(
                lr_rke_in_range(instance->last_high, LR_BIT0_HIGH_US) &&
                lr_rke_in_range(duration, LR_BIT0_LOW_US)) {
                bit = false;
            } else {
                lr_rke_reset_soft(instance);
                break;
            }
            lr_rke_set_bit(&instance->hi, &instance->lo, instance->nbits, bit);
            instance->nbits++;
            instance->decoder.decode_count_bit = instance->nbits;
            if(instance->nbits == LR_FRAME_BITS) {
                lr_rke_try_callback(instance);
            }
        } else {
            lr_rke_reset_soft(instance);
        }
        break;

    default:
        lr_rke_reset_soft(instance);
        break;
    }

    instance->decoder.te_last = duration;
}

uint8_t subghz_protocol_decoder_land_rover_rke_get_hash_data(void* context) {
    furi_check(context);
    SubGhzProtocolDecoderLandRoverRke* instance = context;
    uint64_t mix = instance->generic.data ^ instance->generic.data_2 ^ instance->generic.data_3;
    return (uint8_t)(mix ^ (mix >> 8) ^ (mix >> 16) ^ (mix >> 24) ^ (mix >> 32) ^ (mix >> 40));
}

SubGhzProtocolStatus subghz_protocol_decoder_land_rover_rke_serialize(
    void* context,
    FlipperFormat* flipper_format,
    SubGhzRadioPreset* preset) {
    furi_check(context);
    SubGhzProtocolDecoderLandRoverRke* instance = context;
    return subghz_block_generic_serialize(&instance->generic, flipper_format, preset);
}

SubGhzProtocolStatus subghz_protocol_decoder_land_rover_rke_deserialize(
    void* context,
    FlipperFormat* flipper_format) {
    furi_check(context);
    SubGhzProtocolDecoderLandRoverRke* instance = context;
    SubGhzProtocolStatus ret = subghz_block_generic_deserialize(&instance->generic, flipper_format);
    if(ret == SubGhzProtocolStatusOk) {
        if(instance->generic.data_count_bit == LR_FRAME_BITS) {
            lr_rke_parse_fields(&instance->generic);
        } else {
            ret = SubGhzProtocolStatusErrorValueBitCount;
        }
    }
    return ret;
}

void subghz_protocol_decoder_land_rover_rke_get_string(void* context, FuriString* output) {
    furi_check(context);
    SubGhzProtocolDecoderLandRoverRke* instance = context;
    lr_rke_parse_fields(&instance->generic);

    const uint8_t func = (uint8_t)((instance->generic.cnt >> 2) & 0xF);
    const uint8_t status = (uint8_t)(instance->generic.cnt & 0x3);

    furi_string_cat_printf(
        output,
        "%s 66bit\r\n"
        "Sn:%06lX Btn:%s\r\n"
        "Hop:%08lX\r\n"
        "Func:%X Sts:%X",
        instance->generic.protocol_name,
        (unsigned long)instance->generic.serial,
        lr_rke_btn_name(instance->generic.btn),
        (unsigned long)instance->generic.data_3,
        func,
        status);
}
