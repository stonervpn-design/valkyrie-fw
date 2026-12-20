// Markisol / E-Motion / BOFU / Rollerhouse curtain remote Sub-GHz protocol for Valkyrie.
//
// Ported from KAT (BSD-3-Clause) src/protocols/markisol.rs, itself a port of rtl_433
// src/devices/markisol.c (GPL-2.0, -R 191). Static / fixed code.
//
// Air format: OOK PWM (AM, 433.92 MHz). Each data bit is a HIGH pulse whose width sets
// the value, followed by a LOW gap:  1 = HIGH 348 + LOW 642,  0 = HIGH 670 + LOW 320.
// A frame = HIGH 4886 (sync) LOW 2470 HIGH 1647 (a spurious leading 0 bit) LOW 315 then
// 40 data bits -> a 41-bit row (42 with a trailing pulse).
//
// Decode (markisol_decode): drop the spurious first bit, then for each of five bytes
//   v = (row[j] << 1) | (row[j+1] >> 7);  buf[j] = ~reverse8(v)
// The five bytes must sum to 1 (mod 256), else the frame is rejected.
//   address = buf[0]<<8 | buf[1]   (16-bit serial)
//   control = ((buf[2]>>4) & ~2) | ((buf[3]&0x10)>>3)   (4-bit button)
//
// Storage: generic.data = the five decoded bytes buf[0..4] (40 bits, buf[0] most significant).
// The encoder recomputes buf[4] so the five bytes sum to 1, then re-emits the air frame.

#include "markisol.h"

#include "../blocks/decoder.h"
#include "../blocks/encoder.h"
#include "../blocks/generic.h"

#include <string.h>

#define MK_FRAME_BITS      40u
#define MK_SYNC_HIGH_US    4886u
#define MK_SYNC_GAP_US     2470u
#define MK_SPUR_HIGH_US    1647u
#define MK_SPUR_GAP_US     315u
#define MK_BIT1_HIGH_US    348u
#define MK_BIT1_LOW_US     642u
#define MK_BIT0_HIGH_US    670u
#define MK_BIT0_LOW_US     320u
#define MK_BIT_MID_US      537u // HIGH < 537 => 1, else => 0
#define MK_SYNC_MIN_US     3166u // HIGH > 3166 => sync
#define MK_RESET_LOW_US    2000u // LOW > 2000 ends a row
#define MK_REPEAT_GAP_US   50000u
#define MK_REPEAT_COUNT    4u
#define MK_UPLOAD_CAPACITY 512u
#define MK_ROW_MAX         48u

struct SubGhzProtocolDecoderMarkisol {
    SubGhzProtocolDecoderBase base;
    SubGhzBlockDecoder decoder;
    SubGhzBlockGeneric generic;

    uint8_t row[(MK_ROW_MAX + 7) / 8];
    uint16_t nbits;
};

struct SubGhzProtocolEncoderMarkisol {
    SubGhzProtocolEncoderBase base;
    SubGhzProtocolBlockEncoder encoder;
    SubGhzBlockGeneric generic;
};

static void mk_reset_soft(SubGhzProtocolDecoderMarkisol* instance);
static void mk_parse_fields(SubGhzBlockGeneric* instance);

const SubGhzProtocolDecoder subghz_protocol_markisol_decoder = {
    .alloc = subghz_protocol_decoder_markisol_alloc,
    .free = subghz_protocol_decoder_markisol_free,
    .feed = subghz_protocol_decoder_markisol_feed,
    .reset = subghz_protocol_decoder_markisol_reset,
    .get_hash_data = subghz_protocol_decoder_markisol_get_hash_data,
    .serialize = subghz_protocol_decoder_markisol_serialize,
    .deserialize = subghz_protocol_decoder_markisol_deserialize,
    .get_string = subghz_protocol_decoder_markisol_get_string,
};

const SubGhzProtocolEncoder subghz_protocol_markisol_encoder = {
    .alloc = subghz_protocol_encoder_markisol_alloc,
    .free = subghz_protocol_encoder_markisol_free,
    .deserialize = subghz_protocol_encoder_markisol_deserialize,
    .stop = subghz_protocol_encoder_markisol_stop,
    .yield = subghz_protocol_encoder_markisol_yield,
};

const SubGhzProtocol subghz_protocol_markisol = {
    .name = SUBGHZ_PROTOCOL_MARKISOL_NAME,
    .type = SubGhzProtocolTypeStatic,
    .flag = SubGhzProtocolFlag_433 | SubGhzProtocolFlag_AM | SubGhzProtocolFlag_Decodable |
            SubGhzProtocolFlag_Load | SubGhzProtocolFlag_Save | SubGhzProtocolFlag_Send,
    .decoder = &subghz_protocol_markisol_decoder,
    .encoder = &subghz_protocol_markisol_encoder,
};

// ---- shared helpers ----

static uint8_t mk_reverse8(uint8_t x) {
    x = (uint8_t)(((x & 0xF0u) >> 4) | ((x & 0x0Fu) << 4));
    x = (uint8_t)(((x & 0xCCu) >> 2) | ((x & 0x33u) << 2));
    x = (uint8_t)(((x & 0xAAu) >> 1) | ((x & 0x55u) << 1));
    return x;
}

static void mk_unpack(uint64_t data, uint8_t buf[5]) {
    for(uint8_t j = 0; j < 5; j++) {
        buf[j] = (uint8_t)((data >> (8u * (4u - j))) & 0xFFu);
    }
}

static uint64_t mk_pack(const uint8_t buf[5]) {
    uint64_t d = 0;
    for(uint8_t j = 0; j < 5; j++) {
        d = (d << 8) | buf[j];
    }
    return d;
}

static void mk_parse_fields(SubGhzBlockGeneric* instance) {
    uint8_t buf[5];
    mk_unpack(instance->data, buf);
    uint8_t sum = (uint8_t)(buf[0] + buf[1] + buf[2] + buf[3] + buf[4]);
    instance->serial = ((uint32_t)buf[0] << 8) | buf[1];
    instance->btn = (uint8_t)(((buf[2] >> 4) & (uint8_t)~2u) | ((buf[3] & 0x10u) >> 3));
    instance->crc_check = (sum == 1u) ? 1u : 0u;
    instance->data_count_bit = MK_FRAME_BITS;
}

// ---------------------------- encoder ----------------------------

static size_t mk_emit(LevelDuration* up, size_t i, size_t cap, bool level, uint32_t us) {
    if(i < cap) up[i++] = level_duration_make(level, us);
    return i;
}

static bool mk_get_upload(SubGhzProtocolEncoderMarkisol* instance) {
    LevelDuration* up = instance->encoder.upload;
    const size_t cap = MK_UPLOAD_CAPACITY;
    size_t i = 0;

    uint8_t buf[5];
    mk_unpack(instance->generic.data, buf);
    // Recompute the checksum byte so the five bytes sum to 1 (mod 256).
    uint8_t s = (uint8_t)(buf[0] + buf[1] + buf[2] + buf[3]);
    buf[4] = (uint8_t)(1u - s);
    instance->generic.data = mk_pack(buf);

    i = mk_emit(up, i, cap, true, MK_SYNC_HIGH_US);
    i = mk_emit(up, i, cap, false, MK_SYNC_GAP_US);
    i = mk_emit(up, i, cap, true, MK_SPUR_HIGH_US);
    i = mk_emit(up, i, cap, false, MK_SPUR_GAP_US);
    for(uint8_t j = 0; j < 5; j++) {
        uint8_t wb = mk_reverse8((uint8_t)~buf[j]);
        for(int8_t bit = 7; bit >= 0; bit--) {
            if((wb >> bit) & 1u) {
                i = mk_emit(up, i, cap, true, MK_BIT1_HIGH_US);
                i = mk_emit(up, i, cap, false, MK_BIT1_LOW_US);
            } else {
                i = mk_emit(up, i, cap, true, MK_BIT0_HIGH_US);
                i = mk_emit(up, i, cap, false, MK_BIT0_LOW_US);
            }
        }
    }
    i = mk_emit(up, i, cap, false, MK_REPEAT_GAP_US);

    instance->encoder.size_upload = i;
    return i > 0 && i < cap;
}

void* subghz_protocol_encoder_markisol_alloc(SubGhzEnvironment* environment) {
    UNUSED(environment);
    SubGhzProtocolEncoderMarkisol* instance = malloc(sizeof(SubGhzProtocolEncoderMarkisol));
    memset(instance, 0, sizeof(SubGhzProtocolEncoderMarkisol));
    instance->base.protocol = &subghz_protocol_markisol;
    instance->generic.protocol_name = instance->base.protocol->name;
    instance->encoder.repeat = MK_REPEAT_COUNT;
    instance->encoder.size_upload = MK_UPLOAD_CAPACITY;
    instance->encoder.upload = malloc(instance->encoder.size_upload * sizeof(LevelDuration));
    instance->encoder.is_running = false;
    return instance;
}

void subghz_protocol_encoder_markisol_free(void* context) {
    furi_check(context);
    SubGhzProtocolEncoderMarkisol* instance = context;
    free(instance->encoder.upload);
    free(instance);
}

SubGhzProtocolStatus
    subghz_protocol_encoder_markisol_deserialize(void* context, FlipperFormat* flipper_format) {
    furi_check(context);
    SubGhzProtocolEncoderMarkisol* instance = context;
    SubGhzProtocolStatus ret = subghz_block_generic_deserialize(&instance->generic, flipper_format);
    if(ret != SubGhzProtocolStatusOk) return ret;
    if(instance->generic.data_count_bit != MK_FRAME_BITS) {
        return SubGhzProtocolStatusErrorValueBitCount;
    }
    mk_parse_fields(&instance->generic);
    flipper_format_read_uint32(flipper_format, "Repeat", (uint32_t*)&instance->encoder.repeat, 1);
    instance->encoder.front = 0;
    if(!mk_get_upload(instance)) return SubGhzProtocolStatusErrorEncoderGetUpload;
    instance->encoder.is_running = true;
    return SubGhzProtocolStatusOk;
}

void subghz_protocol_encoder_markisol_stop(void* context) {
    SubGhzProtocolEncoderMarkisol* instance = context;
    instance->encoder.is_running = false;
    instance->encoder.front = 0;
}

LevelDuration subghz_protocol_encoder_markisol_yield(void* context) {
    SubGhzProtocolEncoderMarkisol* instance = context;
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

void* subghz_protocol_decoder_markisol_alloc(SubGhzEnvironment* environment) {
    UNUSED(environment);
    SubGhzProtocolDecoderMarkisol* instance = malloc(sizeof(SubGhzProtocolDecoderMarkisol));
    memset(instance, 0, sizeof(SubGhzProtocolDecoderMarkisol));
    instance->base.protocol = &subghz_protocol_markisol;
    instance->generic.protocol_name = instance->base.protocol->name;
    mk_reset_soft(instance);
    return instance;
}

void subghz_protocol_decoder_markisol_free(void* context) {
    furi_check(context);
    free(context);
}

static void mk_reset_soft(SubGhzProtocolDecoderMarkisol* instance) {
    instance->nbits = 0;
    memset(instance->row, 0, sizeof(instance->row));
}

void subghz_protocol_decoder_markisol_reset(void* context) {
    furi_check(context);
    mk_reset_soft(context);
}

static void mk_push_bit(SubGhzProtocolDecoderMarkisol* instance, uint8_t bit) {
    if(instance->nbits >= MK_ROW_MAX) {
        mk_reset_soft(instance);
        return;
    }
    if(bit) {
        instance->row[instance->nbits / 8] |= (uint8_t)(0x80u >> (instance->nbits % 8));
    }
    instance->nbits++;
}

// markisol_decode on the collected row.
static void mk_decode_row(SubGhzProtocolDecoderMarkisol* instance) {
    if(instance->nbits == 41u || instance->nbits == 42u) {
        const uint8_t* b = instance->row;
        uint8_t buf[5];
        uint8_t cksum = 0;
        for(uint8_t j = 0; j < 5; j++) {
            uint8_t v = (uint8_t)((b[j] << 1) | (b[j + 1] >> 7));
            buf[j] = (uint8_t)~mk_reverse8(v);
            cksum = (uint8_t)(cksum + buf[j]);
        }
        if(cksum == 1u) {
            instance->generic.data = mk_pack(buf);
            instance->generic.data_count_bit = MK_FRAME_BITS;
            mk_parse_fields(&instance->generic);
            if(instance->base.callback) {
                instance->base.callback(&instance->base, instance->base.context);
            }
        }
    }
    mk_reset_soft(instance);
}

void subghz_protocol_decoder_markisol_feed(void* context, bool level, uint32_t duration) {
    furi_check(context);
    SubGhzProtocolDecoderMarkisol* instance = context;

    if(level) {
        if(duration > MK_SYNC_MIN_US) {
            mk_decode_row(instance); // sync pulse ends the previous row
        } else if(duration < MK_BIT_MID_US) {
            mk_push_bit(instance, 1u);
        } else {
            mk_push_bit(instance, 0u);
        }
    } else {
        if(duration > MK_RESET_LOW_US) {
            mk_decode_row(instance);
        }
    }
}

uint8_t subghz_protocol_decoder_markisol_get_hash_data(void* context) {
    furi_check(context);
    SubGhzProtocolDecoderMarkisol* instance = context;
    uint64_t mix = instance->generic.data;
    return (uint8_t)(mix ^ (mix >> 8) ^ (mix >> 16) ^ (mix >> 24) ^ (mix >> 32));
}

SubGhzProtocolStatus subghz_protocol_decoder_markisol_serialize(
    void* context,
    FlipperFormat* flipper_format,
    SubGhzRadioPreset* preset) {
    furi_check(context);
    SubGhzProtocolDecoderMarkisol* instance = context;
    return subghz_block_generic_serialize(&instance->generic, flipper_format, preset);
}

SubGhzProtocolStatus
    subghz_protocol_decoder_markisol_deserialize(void* context, FlipperFormat* flipper_format) {
    furi_check(context);
    SubGhzProtocolDecoderMarkisol* instance = context;
    SubGhzProtocolStatus ret = subghz_block_generic_deserialize(&instance->generic, flipper_format);
    if(ret == SubGhzProtocolStatusOk) {
        if(instance->generic.data_count_bit == MK_FRAME_BITS) {
            mk_parse_fields(&instance->generic);
        } else {
            ret = SubGhzProtocolStatusErrorValueBitCount;
        }
    }
    return ret;
}

static const char* mk_btn_name(uint8_t code) {
    switch(code) {
    case 0:
    case 13:
        return "Limit";
    case 1:
        return "Down";
    case 3:
        return "H-Down";
    case 4:
        return "Confirm";
    case 5:
        return "Stop";
    case 12:
        return "Up";
    case 14:
        return "H-Up";
    default:
        return "?";
    }
}

void subghz_protocol_decoder_markisol_get_string(void* context, FuriString* output) {
    furi_check(context);
    SubGhzProtocolDecoderMarkisol* instance = context;
    mk_parse_fields(&instance->generic);
    furi_string_cat_printf(
        output,
        "%s 40bit\r\n"
        "Addr:%04lX\r\n"
        "Btn:%s (%u)",
        instance->generic.protocol_name,
        (unsigned long)instance->generic.serial,
        mk_btn_name(instance->generic.btn),
        (unsigned)instance->generic.btn);
}
