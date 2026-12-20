// Cardin S466-TX2 garage-door remote for Valkyrie.
//
// Ported from KAT (BSD-3-Clause) src/protocols/cardin_s466.rs, which itself ports
// rtl_433 src/devices/cardin.c (r_device "Cardin-S466", decoder 17). Static fixed
// code (tri-state DIP switches), no checksum. KAT is receive-only; Valkyrie adds an
// in-firmware replay encoder that re-emits the stored 24 bits verbatim.
//
// Air format (OOK PWM, rtl_433 convention): a 6150 us sync HIGH, a leading-gap LOW,
// then 24 data bits MSB-first. Each bit is a HIGH pulse then a complementary LOW:
//   bit 1 = short HIGH 730 us / LOW 1400 us
//   bit 0 = long  HIGH 1400 us / LOW 730 us
// Frame repeats; packages >32 ms apart are separate. The device's real carrier is
// 27.195 MHz (rtl_433 runs on any frequency); Valkyrie tags it 433 as that is the
// only in-band SubGHz option. [ASSUMPTION: 433 band tag; repeat gap 20 ms.]
//
// Frame bytes b0,b1,b2 (data = b0<<16 | b1<<8 | b2):
//   button code = b2 & 0x3f, must be one of 0x03/0x06/0x09/0x0C.
//   rbutton index = (b2 & 0x0f)/3 - 1.
//   serial = b0<<10 | b1<<2 | (b2>>6).
//   nine tri-state DIP switches (bit pairs); the (0,1) combination is invalid.

#include "cardin_s466.h"

#include "../blocks/decoder.h"
#include "../blocks/encoder.h"
#include "../blocks/generic.h"

#include <string.h>

#define CARDIN_SYNC_HIGH_US  6150u
#define CARDIN_LEAD_GAP_US   1400u
#define CARDIN_BIT1_HIGH_US  730u
#define CARDIN_BIT1_LOW_US   1400u
#define CARDIN_BIT0_HIGH_US  1400u
#define CARDIN_BIT0_LOW_US   730u
#define CARDIN_REPEAT_GAP_US 20000u
#define CARDIN_REPEAT_COUNT  10u
#define CARDIN_TOL_PCT       25
#define CARDIN_FRAME_BITS    24u
#define CARDIN_UPLOAD_CAPACITY 128u

typedef enum {
    CardinS466DecoderStepReset = 0,
    CardinS466DecoderStepData,
} CardinS466DecoderStep;

struct SubGhzProtocolDecoderCardinS466 {
    SubGhzProtocolDecoderBase base;
    SubGhzBlockDecoder decoder;
    SubGhzBlockGeneric generic;

    uint32_t data;
    uint8_t nbits;
    uint32_t last_high;
    bool have_high;
    bool synced;
};

struct SubGhzProtocolEncoderCardinS466 {
    SubGhzProtocolEncoderBase base;
    SubGhzProtocolBlockEncoder encoder;
    SubGhzBlockGeneric generic;
};

static void cardin_reset_soft(SubGhzProtocolDecoderCardinS466* instance);
static void cardin_parse_fields(SubGhzBlockGeneric* instance);

const SubGhzProtocolDecoder subghz_protocol_cardin_s466_decoder = {
    .alloc = subghz_protocol_decoder_cardin_s466_alloc,
    .free = subghz_protocol_decoder_cardin_s466_free,
    .feed = subghz_protocol_decoder_cardin_s466_feed,
    .reset = subghz_protocol_decoder_cardin_s466_reset,
    .get_hash_data = subghz_protocol_decoder_cardin_s466_get_hash_data,
    .serialize = subghz_protocol_decoder_cardin_s466_serialize,
    .deserialize = subghz_protocol_decoder_cardin_s466_deserialize,
    .get_string = subghz_protocol_decoder_cardin_s466_get_string,
};

const SubGhzProtocolEncoder subghz_protocol_cardin_s466_encoder = {
    .alloc = subghz_protocol_encoder_cardin_s466_alloc,
    .free = subghz_protocol_encoder_cardin_s466_free,
    .deserialize = subghz_protocol_encoder_cardin_s466_deserialize,
    .stop = subghz_protocol_encoder_cardin_s466_stop,
    .yield = subghz_protocol_encoder_cardin_s466_yield,
};

const SubGhzProtocol subghz_protocol_cardin_s466 = {
    .name = SUBGHZ_PROTOCOL_CARDIN_S466_NAME,
    .type = SubGhzProtocolTypeStatic,
    .flag = SubGhzProtocolFlag_433 | SubGhzProtocolFlag_AM | SubGhzProtocolFlag_Decodable |
            SubGhzProtocolFlag_Load | SubGhzProtocolFlag_Save | SubGhzProtocolFlag_Send,
    .decoder = &subghz_protocol_cardin_s466_decoder,
    .encoder = &subghz_protocol_cardin_s466_encoder,
};

// ---------------------------- helpers ----------------------------

static bool cardin_in_range(uint32_t measured_us, uint32_t ref_us) {
    int32_t diff = (int32_t)measured_us - (int32_t)ref_us;
    if(diff < 0) diff = -diff;
    return (diff * 100) <= ((int32_t)ref_us * CARDIN_TOL_PCT);
}

// The (first, second) bits of DIP switch k (0..8). DIP 6 (k==5) lives in byte 2.
static void cardin_dip_bits(uint32_t data, uint8_t k, bool* first, bool* second) {
    static const uint8_t masks[9] = {8, 16, 32, 64, 128, 0, 1, 2, 4};
    uint8_t b0 = (uint8_t)(data >> 16);
    uint8_t b1 = (uint8_t)(data >> 8);
    uint8_t b2 = (uint8_t)data;
    if(k == 5) {
        *first = (b2 & 128) != 0;
        *second = (b2 & 64) != 0;
    } else {
        *first = (b0 & masks[k]) != 0;
        *second = (b1 & masks[k]) != 0;
    }
}

// rtl_433 cardin_decode gate: button code set + no (0,1) tri-state combination.
static bool cardin_valid(uint32_t data) {
    uint8_t b2 = (uint8_t)data;
    uint8_t btn = b2 & 0x3f;
    if(!(btn == 0x03 || btn == 0x06 || btn == 0x09 || btn == 0x0c)) return false;
    for(uint8_t k = 0; k < 9; k++) {
        bool f, s;
        cardin_dip_bits(data, k, &f, &s);
        if(!f && s) return false;
    }
    return true;
}

static void cardin_parse_fields(SubGhzBlockGeneric* instance) {
    uint32_t data = (uint32_t)(instance->data & 0xFFFFFF);
    uint8_t b0 = (uint8_t)(data >> 16);
    uint8_t b1 = (uint8_t)(data >> 8);
    uint8_t b2 = (uint8_t)data;
    instance->serial = ((uint32_t)b0 << 10) | ((uint32_t)b1 << 2) | (uint32_t)(b2 >> 6);
    instance->btn = (uint8_t)((b2 & 0x0f) / 3 - 1);
    instance->data_count_bit = CARDIN_FRAME_BITS;
}

// ---------------------------- encoder ----------------------------

static size_t cardin_emit(LevelDuration* up, size_t i, size_t cap, bool level, uint32_t us) {
    if(i < cap) up[i++] = level_duration_make(level, us);
    return i;
}

static bool cardin_get_upload(SubGhzProtocolEncoderCardinS466* instance) {
    LevelDuration* up = instance->encoder.upload;
    const size_t cap = CARDIN_UPLOAD_CAPACITY;
    size_t i = 0;
    uint32_t data = (uint32_t)(instance->generic.data & 0xFFFFFF);

    i = cardin_emit(up, i, cap, true, CARDIN_SYNC_HIGH_US);
    i = cardin_emit(up, i, cap, false, CARDIN_LEAD_GAP_US);
    for(uint8_t b = 0; b < CARDIN_FRAME_BITS; b++) {
        bool bit = (data >> (CARDIN_FRAME_BITS - 1u - b)) & 1u;
        if(bit) {
            i = cardin_emit(up, i, cap, true, CARDIN_BIT1_HIGH_US);
            i = cardin_emit(up, i, cap, false, CARDIN_BIT1_LOW_US);
        } else {
            i = cardin_emit(up, i, cap, true, CARDIN_BIT0_HIGH_US);
            i = cardin_emit(up, i, cap, false, CARDIN_BIT0_LOW_US);
        }
    }
    i = cardin_emit(up, i, cap, false, CARDIN_REPEAT_GAP_US);

    instance->encoder.size_upload = i;
    return i > 0 && i < cap;
}

void* subghz_protocol_encoder_cardin_s466_alloc(SubGhzEnvironment* environment) {
    UNUSED(environment);
    SubGhzProtocolEncoderCardinS466* instance = malloc(sizeof(SubGhzProtocolEncoderCardinS466));
    memset(instance, 0, sizeof(SubGhzProtocolEncoderCardinS466));
    instance->base.protocol = &subghz_protocol_cardin_s466;
    instance->generic.protocol_name = instance->base.protocol->name;
    instance->encoder.repeat = CARDIN_REPEAT_COUNT;
    instance->encoder.size_upload = CARDIN_UPLOAD_CAPACITY;
    instance->encoder.upload = malloc(instance->encoder.size_upload * sizeof(LevelDuration));
    instance->encoder.is_running = false;
    return instance;
}

void subghz_protocol_encoder_cardin_s466_free(void* context) {
    furi_check(context);
    SubGhzProtocolEncoderCardinS466* instance = context;
    free(instance->encoder.upload);
    free(instance);
}

SubGhzProtocolStatus
    subghz_protocol_encoder_cardin_s466_deserialize(void* context, FlipperFormat* flipper_format) {
    furi_check(context);
    SubGhzProtocolEncoderCardinS466* instance = context;
    SubGhzProtocolStatus ret = subghz_block_generic_deserialize(&instance->generic, flipper_format);
    if(ret != SubGhzProtocolStatusOk) return ret;
    if(instance->generic.data_count_bit != CARDIN_FRAME_BITS) {
        return SubGhzProtocolStatusErrorValueBitCount;
    }
    cardin_parse_fields(&instance->generic);
    flipper_format_read_uint32(flipper_format, "Repeat", (uint32_t*)&instance->encoder.repeat, 1);
    instance->encoder.front = 0;
    if(!cardin_get_upload(instance)) return SubGhzProtocolStatusErrorEncoderGetUpload;
    instance->encoder.is_running = true;
    return SubGhzProtocolStatusOk;
}

void subghz_protocol_encoder_cardin_s466_stop(void* context) {
    SubGhzProtocolEncoderCardinS466* instance = context;
    instance->encoder.is_running = false;
    instance->encoder.front = 0;
}

LevelDuration subghz_protocol_encoder_cardin_s466_yield(void* context) {
    SubGhzProtocolEncoderCardinS466* instance = context;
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

void* subghz_protocol_decoder_cardin_s466_alloc(SubGhzEnvironment* environment) {
    UNUSED(environment);
    SubGhzProtocolDecoderCardinS466* instance = malloc(sizeof(SubGhzProtocolDecoderCardinS466));
    memset(instance, 0, sizeof(SubGhzProtocolDecoderCardinS466));
    instance->base.protocol = &subghz_protocol_cardin_s466;
    instance->generic.protocol_name = instance->base.protocol->name;
    cardin_reset_soft(instance);
    return instance;
}

void subghz_protocol_decoder_cardin_s466_free(void* context) {
    furi_check(context);
    free(context);
}

static void cardin_reset_soft(SubGhzProtocolDecoderCardinS466* instance) {
    instance->decoder.parser_step = CardinS466DecoderStepReset;
    instance->data = 0;
    instance->nbits = 0;
    instance->last_high = 0;
    instance->have_high = false;
    instance->synced = false;
}

void subghz_protocol_decoder_cardin_s466_reset(void* context) {
    furi_check(context);
    cardin_reset_soft(context);
}

static void cardin_try_callback(SubGhzProtocolDecoderCardinS466* instance) {
    if(!cardin_valid(instance->data)) {
        cardin_reset_soft(instance);
        return;
    }
    instance->generic.data = instance->data;
    instance->generic.data_count_bit = CARDIN_FRAME_BITS;
    cardin_parse_fields(&instance->generic);
    if(instance->base.callback) {
        instance->base.callback(&instance->base, instance->base.context);
    }
    cardin_reset_soft(instance);
}

void subghz_protocol_decoder_cardin_s466_feed(void* context, bool level, uint32_t duration) {
    furi_check(context);
    SubGhzProtocolDecoderCardinS466* instance = context;

    switch(instance->decoder.parser_step) {
    case CardinS466DecoderStepReset:
        if(level) {
            instance->last_high = duration;
            instance->have_high = true;
        } else if(instance->have_high && cardin_in_range(instance->last_high, CARDIN_SYNC_HIGH_US)) {
            // sync pulse + leading gap: start reading bits
            instance->decoder.parser_step = CardinS466DecoderStepData;
            instance->data = 0;
            instance->nbits = 0;
            instance->have_high = false;
        } else {
            instance->have_high = false;
        }
        break;

    case CardinS466DecoderStepData:
        if(level) {
            instance->last_high = duration;
            instance->have_high = true;
        } else if(instance->have_high) {
            instance->have_high = false;
            bool bit;
            if(cardin_in_range(instance->last_high, CARDIN_BIT1_HIGH_US)) {
                bit = true;
            } else if(cardin_in_range(instance->last_high, CARDIN_BIT0_HIGH_US)) {
                bit = false;
            } else {
                cardin_reset_soft(instance);
                break;
            }
            instance->data = (instance->data << 1) | (bit ? 1u : 0u);
            instance->nbits++;
            instance->decoder.decode_count_bit = instance->nbits;
            if(instance->nbits == CARDIN_FRAME_BITS) {
                cardin_try_callback(instance);
            }
        } else {
            cardin_reset_soft(instance);
        }
        break;

    default:
        cardin_reset_soft(instance);
        break;
    }

    instance->decoder.te_last = duration;
}

uint8_t subghz_protocol_decoder_cardin_s466_get_hash_data(void* context) {
    furi_check(context);
    SubGhzProtocolDecoderCardinS466* instance = context;
    uint64_t mix = instance->generic.data;
    return (uint8_t)(mix ^ (mix >> 8) ^ (mix >> 16) ^ (mix >> 24));
}

SubGhzProtocolStatus subghz_protocol_decoder_cardin_s466_serialize(
    void* context,
    FlipperFormat* flipper_format,
    SubGhzRadioPreset* preset) {
    furi_check(context);
    SubGhzProtocolDecoderCardinS466* instance = context;
    return subghz_block_generic_serialize(&instance->generic, flipper_format, preset);
}

SubGhzProtocolStatus
    subghz_protocol_decoder_cardin_s466_deserialize(void* context, FlipperFormat* flipper_format) {
    furi_check(context);
    SubGhzProtocolDecoderCardinS466* instance = context;
    SubGhzProtocolStatus ret = subghz_block_generic_deserialize(&instance->generic, flipper_format);
    if(ret == SubGhzProtocolStatusOk) {
        if(instance->generic.data_count_bit == CARDIN_FRAME_BITS) {
            cardin_parse_fields(&instance->generic);
        } else {
            ret = SubGhzProtocolStatusErrorValueBitCount;
        }
    }
    return ret;
}

void subghz_protocol_decoder_cardin_s466_get_string(void* context, FuriString* output) {
    furi_check(context);
    SubGhzProtocolDecoderCardinS466* instance = context;
    cardin_parse_fields(&instance->generic);

    static const char* rbutton[4] = {"11R", "10R", "01R", "00L?"};
    uint8_t idx = instance->generic.btn & 3;

    furi_string_cat_printf(
        output,
        "%s 24bit\r\n"
        "Key:%06lX\r\n"
        "Sn:%05lX Btn:%s",
        instance->generic.protocol_name,
        (unsigned long)(instance->generic.data & 0xFFFFFF),
        (unsigned long)instance->generic.serial,
        rbutton[idx]);
}
