// Proteco MOVER gate remote for Valkyrie.
//
// Ported from KAT (BSD-3-Clause) src/protocols/proteco.rs (itself a port of
// RogueMaster lib/subghz/protocols/proteco.c). Static 24-bit fixed code: a 22-bit
// serial + a 2-bit button, no checksum. Decoder + in-firmware replay encoder.
//
// Air format (AM, 433.92 MHz): CAME-style line coding at Te ~= 440 us. A guard LOW
// of 20.5*Te (~9020 us), a start HIGH of Te, then 24 cells MSB-first, each a LOW
// then a HIGH:
//   bit 1 = LOW 2*Te (880) + HIGH Te (440)
//   bit 0 = LOW Te (440)   + HIGH 2*Te (880)
// The frame repeats while the button is held; the LOW that closes one frame is the
// next frame's guard. On decode the guard must be 18.5..=22.5 of the frame's own
// mean Te (te = sum of start bit + cells over 3*24 + 1), which keeps out foreign
// 24-bit frames that merely sit near 9 ms.
//
// Fields: serial = bits 23..2 (22 bits); button = low 2 bits via table (raw 2->1 A,
// 0->2 B, 1->3 C, 3->4). No counter.

#include "proteco.h"

#include "../blocks/decoder.h"
#include "../blocks/encoder.h"
#include "../blocks/generic.h"

#include <string.h>

#define PROTECO_TE_SHORT    440u
#define PROTECO_TE_LONG     880u
#define PROTECO_TE_DELTA    150u
#define PROTECO_FRAME_BITS  24u
#define PROTECO_GUARD_MIN   (PROTECO_TE_SHORT * 4u) // 1760
#define PROTECO_GUARD_X2_MIN 37u
#define PROTECO_GUARD_X2_MAX 45u
#define PROTECO_GUARD_X2     41u
#define PROTECO_REPEAT_COUNT 10u
#define PROTECO_UPLOAD_CAPACITY 64u

typedef enum {
    ProtecoStepReset = 0,
    ProtecoStepFoundStartBit,
    ProtecoStepSaveDuration,
    ProtecoStepCheckDuration,
} ProtecoStep;

struct SubGhzProtocolDecoderProteco {
    SubGhzProtocolDecoderBase base;
    SubGhzBlockDecoder decoder;
    SubGhzBlockGeneric generic;

    uint64_t decode_data;
    uint8_t decode_count_bit;
    uint32_t te;
    uint32_t guard;
    uint32_t proteco_te_last;
};

struct SubGhzProtocolEncoderProteco {
    SubGhzProtocolEncoderBase base;
    SubGhzProtocolBlockEncoder encoder;
    SubGhzBlockGeneric generic;
};

static void proteco_reset_soft(SubGhzProtocolDecoderProteco* instance);
static void proteco_parse_fields(SubGhzBlockGeneric* instance);

const SubGhzProtocolDecoder subghz_protocol_proteco_decoder = {
    .alloc = subghz_protocol_decoder_proteco_alloc,
    .free = subghz_protocol_decoder_proteco_free,
    .feed = subghz_protocol_decoder_proteco_feed,
    .reset = subghz_protocol_decoder_proteco_reset,
    .get_hash_data = subghz_protocol_decoder_proteco_get_hash_data,
    .serialize = subghz_protocol_decoder_proteco_serialize,
    .deserialize = subghz_protocol_decoder_proteco_deserialize,
    .get_string = subghz_protocol_decoder_proteco_get_string,
};

const SubGhzProtocolEncoder subghz_protocol_proteco_encoder = {
    .alloc = subghz_protocol_encoder_proteco_alloc,
    .free = subghz_protocol_encoder_proteco_free,
    .deserialize = subghz_protocol_encoder_proteco_deserialize,
    .stop = subghz_protocol_encoder_proteco_stop,
    .yield = subghz_protocol_encoder_proteco_yield,
};

const SubGhzProtocol subghz_protocol_proteco = {
    .name = SUBGHZ_PROTOCOL_PROTECO_NAME,
    .type = SubGhzProtocolTypeStatic,
    .flag = SubGhzProtocolFlag_433 | SubGhzProtocolFlag_AM | SubGhzProtocolFlag_Decodable |
            SubGhzProtocolFlag_Load | SubGhzProtocolFlag_Save | SubGhzProtocolFlag_Send,
    .decoder = &subghz_protocol_proteco_decoder,
    .encoder = &subghz_protocol_proteco_encoder,
};

// ---------------------------- helpers ----------------------------

static uint32_t proteco_abs_diff(uint32_t a, uint32_t b) {
    return (a > b) ? (a - b) : (b - a);
}

// The low 2 bits -> the button, 1..=4 (BTN = [0x2,0x3,0x1,0x4]).
static uint8_t proteco_btn(uint64_t data) {
    static const uint8_t btn[4] = {0x2, 0x3, 0x1, 0x4};
    return btn[data & 0x3];
}

static void proteco_parse_fields(SubGhzBlockGeneric* instance) {
    uint64_t data = instance->data & 0xFFFFFF;
    instance->serial = (uint32_t)((data >> 2) & 0x3FFFFF);
    instance->btn = proteco_btn(data);
    instance->data_count_bit = PROTECO_FRAME_BITS;
}

// ---------------------------- encoder ----------------------------

static size_t proteco_emit(LevelDuration* up, size_t i, size_t cap, bool level, uint32_t us) {
    if(i < cap) up[i++] = level_duration_make(level, us);
    return i;
}

static bool proteco_get_upload(SubGhzProtocolEncoderProteco* instance) {
    LevelDuration* up = instance->encoder.upload;
    const size_t cap = PROTECO_UPLOAD_CAPACITY;
    size_t i = 0;
    uint64_t data = instance->generic.data & 0xFFFFFF;

    // guard + start bit
    i = proteco_emit(up, i, cap, false, PROTECO_TE_SHORT * PROTECO_GUARD_X2 / 2u); // 9020
    i = proteco_emit(up, i, cap, true, PROTECO_TE_SHORT);
    for(int b = (int)PROTECO_FRAME_BITS - 1; b >= 0; b--) {
        if((data >> b) & 1) {
            i = proteco_emit(up, i, cap, false, PROTECO_TE_LONG);
            i = proteco_emit(up, i, cap, true, PROTECO_TE_SHORT);
        } else {
            i = proteco_emit(up, i, cap, false, PROTECO_TE_SHORT);
            i = proteco_emit(up, i, cap, true, PROTECO_TE_LONG);
        }
    }
    // upload ends on the last cell's HIGH; the loop's next guard separates copies.

    instance->encoder.size_upload = i;
    return i > 0 && i < cap;
}

void* subghz_protocol_encoder_proteco_alloc(SubGhzEnvironment* environment) {
    UNUSED(environment);
    SubGhzProtocolEncoderProteco* instance = malloc(sizeof(SubGhzProtocolEncoderProteco));
    memset(instance, 0, sizeof(SubGhzProtocolEncoderProteco));
    instance->base.protocol = &subghz_protocol_proteco;
    instance->generic.protocol_name = instance->base.protocol->name;
    instance->encoder.repeat = PROTECO_REPEAT_COUNT;
    instance->encoder.size_upload = PROTECO_UPLOAD_CAPACITY;
    instance->encoder.upload = malloc(instance->encoder.size_upload * sizeof(LevelDuration));
    instance->encoder.is_running = false;
    return instance;
}

void subghz_protocol_encoder_proteco_free(void* context) {
    furi_check(context);
    SubGhzProtocolEncoderProteco* instance = context;
    free(instance->encoder.upload);
    free(instance);
}

SubGhzProtocolStatus
    subghz_protocol_encoder_proteco_deserialize(void* context, FlipperFormat* flipper_format) {
    furi_check(context);
    SubGhzProtocolEncoderProteco* instance = context;
    SubGhzProtocolStatus ret = subghz_block_generic_deserialize(&instance->generic, flipper_format);
    if(ret != SubGhzProtocolStatusOk) return ret;
    if(instance->generic.data_count_bit != PROTECO_FRAME_BITS) {
        return SubGhzProtocolStatusErrorValueBitCount;
    }
    proteco_parse_fields(&instance->generic);
    flipper_format_read_uint32(flipper_format, "Repeat", (uint32_t*)&instance->encoder.repeat, 1);
    instance->encoder.front = 0;
    if(!proteco_get_upload(instance)) return SubGhzProtocolStatusErrorEncoderGetUpload;
    instance->encoder.is_running = true;
    return SubGhzProtocolStatusOk;
}

void subghz_protocol_encoder_proteco_stop(void* context) {
    SubGhzProtocolEncoderProteco* instance = context;
    instance->encoder.is_running = false;
    instance->encoder.front = 0;
}

LevelDuration subghz_protocol_encoder_proteco_yield(void* context) {
    SubGhzProtocolEncoderProteco* instance = context;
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

void* subghz_protocol_decoder_proteco_alloc(SubGhzEnvironment* environment) {
    UNUSED(environment);
    SubGhzProtocolDecoderProteco* instance = malloc(sizeof(SubGhzProtocolDecoderProteco));
    memset(instance, 0, sizeof(SubGhzProtocolDecoderProteco));
    instance->base.protocol = &subghz_protocol_proteco;
    instance->generic.protocol_name = instance->base.protocol->name;
    proteco_reset_soft(instance);
    return instance;
}

void subghz_protocol_decoder_proteco_free(void* context) {
    furi_check(context);
    free(context);
}

static void proteco_reset_soft(SubGhzProtocolDecoderProteco* instance) {
    instance->decoder.parser_step = ProtecoStepReset;
    instance->decode_data = 0;
    instance->decode_count_bit = 0;
    instance->te = 0;
    instance->guard = 0;
    instance->proteco_te_last = 0;
}

void subghz_protocol_decoder_proteco_reset(void* context) {
    furi_check(context);
    proteco_reset_soft(context);
}

// Is the guard 18.5..=22.5 of the frame's own mean Te? (C uint32 arithmetic.)
static bool proteco_guard_ok(SubGhzProtocolDecoderProteco* instance) {
    uint32_t te = instance->te / ((uint32_t)instance->decode_count_bit * 3u + 1u);
    return instance->guard >= te * PROTECO_GUARD_X2_MIN / 2u &&
           instance->guard <= te * PROTECO_GUARD_X2_MAX / 2u;
}

static void proteco_emit_frame(SubGhzProtocolDecoderProteco* instance) {
    instance->generic.data = instance->decode_data & 0xFFFFFF;
    instance->generic.data_count_bit = PROTECO_FRAME_BITS;
    proteco_parse_fields(&instance->generic);
    instance->decoder.decode_data = instance->generic.data;
    instance->decoder.decode_count_bit = PROTECO_FRAME_BITS;
    if(instance->base.callback) {
        instance->base.callback(&instance->base, instance->base.context);
    }
}

void subghz_protocol_decoder_proteco_feed(void* context, bool level, uint32_t duration) {
    furi_check(context);
    SubGhzProtocolDecoderProteco* instance = context;

    switch(instance->decoder.parser_step) {
    case ProtecoStepReset:
        if(!level && duration >= PROTECO_GUARD_MIN) {
            instance->guard = duration;
            instance->decoder.parser_step = ProtecoStepFoundStartBit;
        }
        break;

    case ProtecoStepFoundStartBit:
        if(level && proteco_abs_diff(duration, PROTECO_TE_SHORT) < PROTECO_TE_DELTA) {
            instance->decode_data = 0;
            instance->decode_count_bit = 0;
            instance->te = duration;
            instance->decoder.parser_step = ProtecoStepSaveDuration;
        } else {
            instance->decoder.parser_step = ProtecoStepReset;
        }
        break;

    case ProtecoStepSaveDuration: // a cell opens on the LOW
        if(level) {
            instance->decoder.parser_step = ProtecoStepReset;
            break;
        }
        if(duration >= PROTECO_GUARD_MIN) {
            // this LOW ends the frame and becomes the next frame's guard
            if(instance->decode_count_bit == PROTECO_FRAME_BITS && proteco_guard_ok(instance)) {
                proteco_emit_frame(instance);
            }
            instance->guard = duration;
            instance->decoder.parser_step = ProtecoStepFoundStartBit;
            break;
        }
        instance->proteco_te_last = duration;
        instance->te += duration;
        instance->decoder.parser_step = ProtecoStepCheckDuration;
        break;

    case ProtecoStepCheckDuration: // and closes on the HIGH
        if(!level) {
            instance->decoder.parser_step = ProtecoStepReset;
            break;
        }
        {
            int bit = -1;
            if(proteco_abs_diff(instance->proteco_te_last, PROTECO_TE_SHORT) < PROTECO_TE_DELTA &&
               proteco_abs_diff(duration, PROTECO_TE_LONG) < PROTECO_TE_DELTA) {
                bit = 0;
            } else if(
                proteco_abs_diff(instance->proteco_te_last, PROTECO_TE_LONG) < PROTECO_TE_DELTA &&
                proteco_abs_diff(duration, PROTECO_TE_SHORT) < PROTECO_TE_DELTA) {
                bit = 1;
            }
            if(bit < 0) {
                instance->decoder.parser_step = ProtecoStepReset;
                break;
            }
            instance->decode_data = (instance->decode_data << 1) | (uint64_t)bit;
            instance->decode_count_bit++;
            instance->te += duration;
            instance->decoder.parser_step = ProtecoStepSaveDuration;
        }
        break;

    default:
        instance->decoder.parser_step = ProtecoStepReset;
        break;
    }

    instance->decoder.te_last = duration;
}

uint8_t subghz_protocol_decoder_proteco_get_hash_data(void* context) {
    furi_check(context);
    SubGhzProtocolDecoderProteco* instance = context;
    uint64_t mix = instance->generic.data;
    return (uint8_t)(mix ^ (mix >> 8) ^ (mix >> 16));
}

SubGhzProtocolStatus subghz_protocol_decoder_proteco_serialize(
    void* context,
    FlipperFormat* flipper_format,
    SubGhzRadioPreset* preset) {
    furi_check(context);
    SubGhzProtocolDecoderProteco* instance = context;
    return subghz_block_generic_serialize(&instance->generic, flipper_format, preset);
}

SubGhzProtocolStatus
    subghz_protocol_decoder_proteco_deserialize(void* context, FlipperFormat* flipper_format) {
    furi_check(context);
    SubGhzProtocolDecoderProteco* instance = context;
    SubGhzProtocolStatus ret = subghz_block_generic_deserialize(&instance->generic, flipper_format);
    if(ret == SubGhzProtocolStatusOk) {
        if(instance->generic.data_count_bit == PROTECO_FRAME_BITS) {
            proteco_parse_fields(&instance->generic);
        } else {
            ret = SubGhzProtocolStatusErrorValueBitCount;
        }
    }
    return ret;
}

void subghz_protocol_decoder_proteco_get_string(void* context, FuriString* output) {
    furi_check(context);
    SubGhzProtocolDecoderProteco* instance = context;
    proteco_parse_fields(&instance->generic);

    static const char* names[5] = {"?", "A", "B", "C", "?"};
    uint8_t btn = instance->generic.btn;
    const char* name = (btn <= 4) ? names[btn] : "?";

    furi_string_cat_printf(
        output,
        "%s 24bit\r\n"
        "Key:%06lX\r\n"
        "Sn:%05lX Btn:%s",
        instance->generic.protocol_name,
        (unsigned long)(instance->generic.data & 0xFFFFFF),
        (unsigned long)instance->generic.serial,
        name);
}
