#include "superrollo.h"

#include "common.h"
#include "../blocks/const.h"
#include "../blocks/decoder.h"
#include "../blocks/encoder.h"
#include "../blocks/generic.h"
#include "../blocks/math.h"
#include <stdlib.h>
#include <string.h>

// Superrollo GW60 (HCS361) roller-shutter remotes: 64-bit OOK PWM @433.92.
// Ported from Mayhem ism/SSuperrollo.kt (fprotos/s-superrollo.hpp).
// PWM: bit 1 = te_short high + te_long low; bit 0 = te_long high + te_short low.
// Preamble = >=4 x (short high + long low), sync = (te_short*10 high + te_short*10 low).
// The code is an HCS361 rolling code (KeeLoq family); this decodes/replays the raw 64-bit
// frame (fixed capture) — it does not predict the next rolling code.

#define TAG                       "SubGhzProtocolSuperrollo"
#define SUPERROLLO_UPLOAD_CAPACITY 256U

static const SubGhzBlockConst subghz_protocol_superrollo_const = {
    .te_short = 450,
    .te_long = 900,
    .te_delta = 200,
    .min_count_bit_for_found = 64,
};

struct SubGhzProtocolDecoderSuperrollo {
    SubGhzProtocolDecoderBase base;
    SubGhzBlockDecoder decoder;
    SubGhzBlockGeneric generic;
    uint16_t header_count;
};

struct SubGhzProtocolEncoderSuperrollo {
    SubGhzProtocolEncoderBase base;
    SubGhzProtocolBlockEncoder encoder;
    SubGhzBlockGeneric generic;
};

SUBGHZ_ASSERT_DECODER_COMMON_LAYOUT(SubGhzProtocolDecoderSuperrollo);
SUBGHZ_ASSERT_ENCODER_GENERIC_LAYOUT(SubGhzProtocolEncoderSuperrollo);

typedef enum {
    SuperrolloDecoderStepReset = 0,
    SuperrolloDecoderStepPreambleLow,
    SuperrolloDecoderStepSyncLow,
    SuperrolloDecoderStepSave,
    SuperrolloDecoderStepCheck,
} SuperrolloDecoderStep;

const SubGhzProtocolDecoder subghz_protocol_superrollo_decoder = {
    .alloc = subghz_protocol_decoder_superrollo_alloc,
    .free = subghz_protocol_decoder_common_free,
    .feed = subghz_protocol_decoder_superrollo_feed,
    .reset = subghz_protocol_decoder_common_reset,
    .get_hash_data = subghz_protocol_decoder_common_get_hash_data,
    .serialize = subghz_protocol_decoder_common_serialize,
    .deserialize = subghz_protocol_decoder_superrollo_deserialize,
    .get_string = subghz_protocol_decoder_common_get_string,
};

const SubGhzProtocolEncoder subghz_protocol_superrollo_encoder = {
    .alloc = subghz_protocol_encoder_superrollo_alloc,
    .free = subghz_protocol_encoder_superrollo_free,
    .deserialize = subghz_protocol_encoder_superrollo_deserialize,
    .stop = subghz_protocol_encoder_superrollo_stop,
    .yield = subghz_protocol_encoder_superrollo_yield,
};

const SubGhzProtocol subghz_protocol_superrollo = {
    .name = SUBGHZ_PROTOCOL_SUPERROLLO_NAME,
    .type = SubGhzProtocolTypeDynamic,
    .flag = SubGhzProtocolFlag_433 | SubGhzProtocolFlag_315 | SubGhzProtocolFlag_AM |
            SubGhzProtocolFlag_Decodable | SubGhzProtocolFlag_Load | SubGhzProtocolFlag_Save |
            SubGhzProtocolFlag_Send,
    .decoder = &subghz_protocol_superrollo_decoder,
    .encoder = &subghz_protocol_superrollo_encoder,
};

void* subghz_protocol_decoder_superrollo_alloc(SubGhzEnvironment* environment) {
    UNUSED(environment);
    return subghz_protocol_decoder_common_alloc(
        sizeof(SubGhzProtocolDecoderSuperrollo), &subghz_protocol_superrollo);
}

static void subghz_protocol_decoder_superrollo_emit_frame(SubGhzProtocolDecoderSuperrollo* instance) {
    if(instance->decoder.decode_count_bit >=
           subghz_protocol_superrollo_const.min_count_bit_for_found &&
       instance->decoder.decode_count_bit <=
           subghz_protocol_superrollo_const.min_count_bit_for_found + 3) {
        instance->generic.serial = 0;
        instance->generic.btn = 0;
        instance->generic.data = instance->decoder.decode_data;
        instance->generic.data_count_bit =
            subghz_protocol_superrollo_const.min_count_bit_for_found;
        if(instance->base.callback)
            instance->base.callback(&instance->base, instance->base.context);
    }
    instance->decoder.parser_step = SuperrolloDecoderStepReset;
    instance->decoder.decode_data = 0;
    instance->decoder.decode_count_bit = 0;
    instance->header_count = 0;
}

void subghz_protocol_decoder_superrollo_feed(void* context, bool level, uint32_t duration) {
    furi_assert(context);
    SubGhzProtocolDecoderSuperrollo* instance = context;
    const SubGhzBlockConst* k = &subghz_protocol_superrollo_const;

    switch(instance->decoder.parser_step) {
    case SuperrolloDecoderStepReset:
        if(level) {
            if(DURATION_DIFF(duration, k->te_short) < k->te_delta) {
                instance->header_count++;
                instance->decoder.parser_step = SuperrolloDecoderStepPreambleLow;
            } else if(
                instance->header_count >= 4 &&
                DURATION_DIFF(duration, k->te_short * 10) < k->te_delta * 10) {
                instance->decoder.parser_step = SuperrolloDecoderStepSyncLow;
            } else {
                instance->header_count = 0;
            }
        } else {
            instance->header_count = 0;
        }
        break;
    case SuperrolloDecoderStepPreambleLow:
        if(!level && DURATION_DIFF(duration, k->te_long) < k->te_delta) {
            instance->decoder.parser_step = SuperrolloDecoderStepReset;
        } else {
            instance->decoder.parser_step = SuperrolloDecoderStepReset;
            instance->header_count = 0;
        }
        break;
    case SuperrolloDecoderStepSyncLow:
        if(!level && DURATION_DIFF(duration, k->te_short * 10) < k->te_delta * 10) {
            instance->decoder.parser_step = SuperrolloDecoderStepSave;
            instance->decoder.decode_data = 0;
            instance->decoder.decode_count_bit = 0;
        } else {
            instance->decoder.parser_step = SuperrolloDecoderStepReset;
            instance->header_count = 0;
        }
        break;
    case SuperrolloDecoderStepSave:
        if(level) {
            instance->decoder.te_last = duration;
            instance->decoder.parser_step = SuperrolloDecoderStepCheck;
        } else if(duration >= k->te_short * 12) {
            subghz_protocol_decoder_superrollo_emit_frame(instance);
        }
        break;
    case SuperrolloDecoderStepCheck:
        if(!level) {
            if(DURATION_DIFF(instance->decoder.te_last, k->te_short) < k->te_delta &&
               DURATION_DIFF(duration, k->te_long) < k->te_delta) {
                if(instance->decoder.decode_count_bit < k->min_count_bit_for_found)
                    subghz_protocol_blocks_add_bit(&instance->decoder, 1);
                else
                    instance->decoder.decode_count_bit++;
                instance->decoder.parser_step = SuperrolloDecoderStepSave;
            } else if(
                DURATION_DIFF(instance->decoder.te_last, k->te_long) < k->te_delta &&
                DURATION_DIFF(duration, k->te_short) < k->te_delta) {
                if(instance->decoder.decode_count_bit < k->min_count_bit_for_found)
                    subghz_protocol_blocks_add_bit(&instance->decoder, 0);
                else
                    instance->decoder.decode_count_bit++;
                instance->decoder.parser_step = SuperrolloDecoderStepSave;
            } else if(duration >= k->te_short * 12) {
                subghz_protocol_decoder_superrollo_emit_frame(instance);
            } else {
                instance->decoder.parser_step = SuperrolloDecoderStepReset;
                instance->header_count = 0;
            }
        } else {
            instance->decoder.parser_step = SuperrolloDecoderStepReset;
            instance->header_count = 0;
        }
        break;
    }
}

SubGhzProtocolStatus
    subghz_protocol_decoder_superrollo_deserialize(void* context, FlipperFormat* flipper_format) {
    furi_assert(context);
    SubGhzProtocolDecoderSuperrollo* instance = context;
    SubGhzProtocolStatus ret = SubGhzProtocolStatusError;
    do {
        ret = subghz_block_generic_deserialize(&instance->generic, flipper_format);
        if(ret != SubGhzProtocolStatusOk) break;
        if(instance->generic.data_count_bit !=
           subghz_protocol_superrollo_const.min_count_bit_for_found) {
            FURI_LOG_E(TAG, "Wrong number of bits in key");
            ret = SubGhzProtocolStatusErrorValueBitCount;
            break;
        }
    } while(false);
    return ret;
}

void* subghz_protocol_encoder_superrollo_alloc(SubGhzEnvironment* environment) {
    UNUSED(environment);
    SubGhzProtocolEncoderSuperrollo* instance = calloc(1, sizeof(*instance));
    furi_check(instance);
    instance->base.protocol = &subghz_protocol_superrollo;
    instance->generic.protocol_name = SUBGHZ_PROTOCOL_SUPERROLLO_NAME;
    instance->encoder.upload = malloc(SUPERROLLO_UPLOAD_CAPACITY * sizeof(LevelDuration));
    furi_check(instance->encoder.upload);
    instance->encoder.is_running = false;
    return instance;
}

void subghz_protocol_encoder_superrollo_free(void* context) {
    furi_check(context);
    SubGhzProtocolEncoderSuperrollo* instance = context;
    free(instance->encoder.upload);
    free(instance);
}

void subghz_protocol_encoder_superrollo_stop(void* context) {
    furi_check(context);
    SubGhzProtocolEncoderSuperrollo* instance = context;
    instance->encoder.is_running = false;
    instance->encoder.front = 0;
}

static void superrollo_emit(SubGhzProtocolEncoderSuperrollo* instance, bool level, uint32_t dur) {
    size_t size = instance->encoder.size_upload;
    if(size && level_duration_get_level(instance->encoder.upload[size - 1]) == level) {
        instance->encoder.upload[size - 1] = level_duration_make(
            level, dur + level_duration_get_duration(instance->encoder.upload[size - 1]));
    } else if(size < SUPERROLLO_UPLOAD_CAPACITY) {
        instance->encoder.upload[size] = level_duration_make(level, dur);
        instance->encoder.size_upload++;
    }
}

static void superrollo_build_upload(SubGhzProtocolEncoderSuperrollo* instance) {
    const SubGhzBlockConst* k = &subghz_protocol_superrollo_const;
    instance->encoder.size_upload = 0;
    // preamble: 4 x (short high + long low)
    for(size_t i = 0; i < 4; i++) {
        superrollo_emit(instance, true, k->te_short);
        superrollo_emit(instance, false, k->te_long);
    }
    // sync
    superrollo_emit(instance, true, k->te_short * 10);
    superrollo_emit(instance, false, k->te_short * 10);
    // 64 data bits, MSB first
    uint8_t bits = instance->generic.data_count_bit;
    for(uint8_t i = bits; i > 0; i--) {
        bool bit = (instance->generic.data >> (i - 1)) & 1U;
        if(bit) {
            superrollo_emit(instance, true, k->te_short);
            superrollo_emit(instance, false, k->te_long);
        } else {
            superrollo_emit(instance, true, k->te_long);
            superrollo_emit(instance, false, k->te_short);
        }
    }
    // inter-frame gap
    superrollo_emit(instance, false, k->te_short * 14);
}

SubGhzProtocolStatus
    subghz_protocol_encoder_superrollo_deserialize(void* context, FlipperFormat* flipper_format) {
    furi_check(context);
    SubGhzProtocolEncoderSuperrollo* instance = context;
    subghz_protocol_encoder_superrollo_stop(instance);
    SubGhzProtocolStatus ret = SubGhzProtocolStatusError;
    do {
        ret = subghz_block_generic_deserialize(&instance->generic, flipper_format);
        if(ret != SubGhzProtocolStatusOk) break;
        if(instance->generic.data_count_bit !=
           subghz_protocol_superrollo_const.min_count_bit_for_found) {
            FURI_LOG_E(TAG, "Wrong number of bits in key");
            ret = SubGhzProtocolStatusErrorValueBitCount;
            break;
        }
        uint32_t repeat = 6;
        flipper_format_rewind(flipper_format);
        flipper_format_read_uint32(flipper_format, "Repeat", &repeat, 1);
        instance->encoder.repeat = (repeat == 0) ? 6 : repeat;
        superrollo_build_upload(instance);
        instance->encoder.front = 0;
        instance->encoder.is_running = true;
        ret = SubGhzProtocolStatusOk;
    } while(false);
    return ret;
}

LevelDuration subghz_protocol_encoder_superrollo_yield(void* context) {
    furi_check(context);
    SubGhzProtocolEncoderSuperrollo* instance = context;
    if(!instance->encoder.is_running || !instance->encoder.repeat) {
        instance->encoder.is_running = false;
        return level_duration_reset();
    }
    LevelDuration value = instance->encoder.upload[instance->encoder.front++];
    if(instance->encoder.front == instance->encoder.size_upload) {
        instance->encoder.front = 0;
        if(!subghz_block_generic_global.endless_tx) instance->encoder.repeat--;
    }
    return value;
}
