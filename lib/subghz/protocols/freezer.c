#include "freezer.h"

#include "common.h"
#include "../encode_plugin.h"

#include "../blocks/const.h"
#include "../blocks/decoder.h"
#include "../blocks/encoder.h"
#include "../blocks/generic.h"
#include "../blocks/math.h"

/* Freezer gate remote (433.92 MHz OOK, fixed 24-bit). Ported from RogueMaster's
 * freezer.c (via KaraZajac/KAT, BSD-3-Clause, .kara) to Valkyrie conventions:
 * decoder here, encoder externalized to enc_freezer.fal, get_string inline. */

#define TAG "SubGhzProtocolFreezer"

static const SubGhzBlockConst subghz_protocol_freezer_const = {
    .te_short = 250,
    .te_long = 500,
    .te_delta = 120,
    .min_count_bit_for_found = 24,
};

/* Symbols are classified by a split (not DURATION_DIFF windows): measured classes 158..359
 * and 392..594 are only ~33us apart but each spreads ~200us. SYMBOL_MAX 700 keeps this clear
 * of Princeton (its long symbol is 1170us nominal). */
#define FREEZER_SYMBOL_MIN   120
#define FREEZER_SYMBOL_SPLIT 375 // short at or under, long above
#define FREEZER_SYMBOL_MAX   700

#define FREEZER_GAP_MIN_TE   30
#define FREEZER_GAP_MIN      ((uint32_t)subghz_protocol_freezer_const.te_short * FREEZER_GAP_MIN_TE)

struct SubGhzProtocolDecoderFreezer {
    SubGhzProtocolDecoderBase base;

    SubGhzBlockDecoder decoder;
    SubGhzBlockGeneric generic;
    uint64_t last_data;
};

SUBGHZ_ASSERT_DECODER_COMMON_LAYOUT(SubGhzProtocolDecoderFreezer);

typedef enum {
    FreezerDecoderStepReset = 0,
    FreezerDecoderStepStart,
    FreezerDecoderStepSaveDuration,
    FreezerDecoderStepCheckDuration,
} FreezerDecoderStep;

const SubGhzProtocolDecoder subghz_protocol_freezer_decoder = {
    .alloc = subghz_protocol_decoder_freezer_alloc,
    .free = subghz_protocol_decoder_common_free,

    .feed = subghz_protocol_decoder_freezer_feed,
    .reset = subghz_protocol_decoder_freezer_reset,

    .get_hash_data = subghz_protocol_decoder_common_get_hash_data,
    .serialize = subghz_protocol_decoder_common_serialize,
    .deserialize = subghz_protocol_decoder_freezer_deserialize,
    .get_string = subghz_protocol_decoder_freezer_get_string,
};

static const SubGhzEncoderExternal subghz_protocol_freezer_encoder_ext =
    SUBGHZ_ENCODER_EXTERNAL("enc_freezer");

const SubGhzProtocol subghz_protocol_freezer = {
    .name = SUBGHZ_PROTOCOL_FREEZER_NAME,
    .type = SubGhzProtocolTypeStatic,
    .flag = SubGhzProtocolFlag_433 | SubGhzProtocolFlag_AM | SubGhzProtocolFlag_Decodable |
            SubGhzProtocolFlag_Load | SubGhzProtocolFlag_Save | SubGhzProtocolFlag_Send,

    .decoder = &subghz_protocol_freezer_decoder,
    .encoder = &subghz_protocol_freezer_encoder_ext.vtable,
};

static void subghz_protocol_freezer_check_remote_controller(SubGhzBlockGeneric* instance) {
    instance->serial = (instance->data >> 4) & 0xFFFFF;
    instance->btn = instance->data & 0xF;
}

void* subghz_protocol_decoder_freezer_alloc(SubGhzEnvironment* environment) {
    UNUSED(environment);
    SubGhzProtocolDecoderFreezer* instance = subghz_protocol_decoder_common_alloc(
        sizeof(SubGhzProtocolDecoderFreezer), &subghz_protocol_freezer);
    instance->last_data = 0; // common_alloc does not zero
    return instance;
}

void subghz_protocol_decoder_freezer_reset(void* context) {
    furi_assert(context);
    SubGhzProtocolDecoderFreezer* instance = context;
    instance->decoder.parser_step = FreezerDecoderStepReset;
    instance->last_data = 0;
}

static bool subghz_protocol_freezer_is_short(uint32_t duration) {
    return (duration >= FREEZER_SYMBOL_MIN) && (duration <= FREEZER_SYMBOL_SPLIT);
}

static bool subghz_protocol_freezer_is_long(uint32_t duration) {
    return (duration > FREEZER_SYMBOL_SPLIT) && (duration <= FREEZER_SYMBOL_MAX);
}

void subghz_protocol_decoder_freezer_feed(void* context, bool level, uint32_t duration) {
    furi_assert(context);
    SubGhzProtocolDecoderFreezer* instance = context;

    switch(instance->decoder.parser_step) {
    case FreezerDecoderStepReset:
        if((!level) && (duration >= FREEZER_GAP_MIN)) {
            instance->decoder.decode_data = 0;
            instance->decoder.decode_count_bit = 0;
            instance->decoder.parser_step = FreezerDecoderStepStart;
        }
        break;

    case FreezerDecoderStepStart:
        if(level && subghz_protocol_freezer_is_short(duration)) {
            instance->decoder.parser_step = FreezerDecoderStepSaveDuration;
        } else {
            instance->decoder.parser_step = FreezerDecoderStepReset;
        }
        break;

    case FreezerDecoderStepSaveDuration: // a cell opens on the low
        if(level) {
            instance->decoder.parser_step = FreezerDecoderStepReset;
            break;
        }
        if(duration >= FREEZER_GAP_MIN) {
            /* Only a code that arrived twice running is reported (a held button repeats its
             * frame; a stray run of plausible cells does not). */
            if((instance->decoder.decode_count_bit ==
                subghz_protocol_freezer_const.min_count_bit_for_found) &&
               (instance->decoder.decode_data == instance->last_data) && instance->last_data) {
                instance->generic.data = instance->decoder.decode_data;
                instance->generic.data_count_bit = instance->decoder.decode_count_bit;

                if(instance->base.callback)
                    instance->base.callback(&instance->base, instance->base.context);
            }
            if(instance->decoder.decode_count_bit ==
               subghz_protocol_freezer_const.min_count_bit_for_found) {
                instance->last_data = instance->decoder.decode_data;
            } else {
                instance->last_data = 0;
            }
            instance->decoder.decode_data = 0;
            instance->decoder.decode_count_bit = 0;
            instance->decoder.parser_step = FreezerDecoderStepStart;
            break;
        }
        instance->decoder.te_last = duration;
        instance->decoder.parser_step = FreezerDecoderStepCheckDuration;
        break;

    case FreezerDecoderStepCheckDuration: // and closes on the high
        if(!level) {
            instance->decoder.parser_step = FreezerDecoderStepReset;
            break;
        }
        if(subghz_protocol_freezer_is_short(instance->decoder.te_last) &&
           subghz_protocol_freezer_is_long(duration)) {
            subghz_protocol_blocks_add_bit(&instance->decoder, 1);
            instance->decoder.parser_step = FreezerDecoderStepSaveDuration;
        } else if(
            subghz_protocol_freezer_is_long(instance->decoder.te_last) &&
            subghz_protocol_freezer_is_short(duration)) {
            subghz_protocol_blocks_add_bit(&instance->decoder, 0);
            instance->decoder.parser_step = FreezerDecoderStepSaveDuration;
        } else {
            instance->last_data = 0;
            instance->decoder.parser_step = FreezerDecoderStepReset;
        }
        break;
    }
}

SubGhzProtocolStatus
    subghz_protocol_decoder_freezer_deserialize(void* context, FlipperFormat* flipper_format) {
    furi_assert(context);
    SubGhzProtocolDecoderFreezer* instance = context;
    return subghz_block_generic_deserialize_check_count_bit(
        &instance->generic, flipper_format, subghz_protocol_freezer_const.min_count_bit_for_found);
}

void subghz_protocol_decoder_freezer_get_string(void* context, FuriString* output) {
    furi_assert(context);
    SubGhzProtocolDecoderFreezer* instance = context;

    subghz_protocol_freezer_check_remote_controller(&instance->generic);

    furi_string_cat_printf(
        output,
        "%s %dbit\r\n"
        "Key:0x%06lX\r\n"
        "Sn:0x%05lX Btn:%X\r\n",
        instance->generic.protocol_name,
        instance->generic.data_count_bit,
        (uint32_t)(instance->generic.data & 0xFFFFFF),
        instance->generic.serial,
        instance->generic.btn);
}
