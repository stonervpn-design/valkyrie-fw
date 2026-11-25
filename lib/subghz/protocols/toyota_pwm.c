/**
 * Toyota PWM V0 decoder — see toyota_pwm.h for the protocol summary.
 *
 * Demod matches the verified reference (kf_ref.py): each PWM symbol is MARK+GAP;
 * the bit is the MARK width (short 300us = 0, long 600us = 1), NOT inverted (unlike
 * chrysler.c). Blocks are split on the 15.6ms sync gap. A block is a data candidate
 * iff it is exactly 80 clean symbols. Because the payload has no serial/button/CRC,
 * acceptance is STRUCTURAL and needs one block of look-behind/look-ahead:
 *   preamble_ok : this block (or the block before it) has >=16 leading short marks
 *   repeat_ok   : the next block is an identical 80-bit block (2x per-press repeat)
 *   selfrep_ok  : a 24-bit block R repeats 32 bits apart (bits[i]==bits[i+32] run>=20)
 * A frame is emitted (once per press) when its following block confirms the repeat.
 */
#include "toyota_pwm.h"

#include "../blocks/const.h"
#include "../blocks/decoder.h"
#include "../blocks/generic.h"
#include "../blocks/math.h"
#include "common.h"
#include "decode_plugin.h"

#include <furi.h>
#include <furi_hal.h>
#include <string.h>

#define TAG "SubGhzProtocolToyotaPwm"

#define TPWM_MARK_SHORT  300
#define TPWM_MARK_LONG   600
#define TPWM_MARK_DELTA  150
#define TPWM_GAP_MIN     3200
#define TPWM_GAP_MAX     3900
#define TPWM_SYNC_GAP    10000
#define TPWM_FRAME_BITS  80
#define TPWM_MIN_PREAMBLE 16
#define TPWM_SELFREP_D   32
#define TPWM_SELFREP_MIN 20
#define TPWM_CUR_CAP     96

struct SubGhzProtocolDecoderToyotaPwm {
    SubGhzProtocolDecoderBase base;
    SubGhzBlockDecoder decoder;
    SubGhzBlockGeneric generic;

    // current block collector
    uint32_t mark_dur;
    bool have_mark;
    uint8_t cur_bits[TPWM_CUR_CAP];
    uint16_t cur_n;
    bool cur_clean;
    uint16_t cur_run; // current consecutive short-mark run
    uint16_t cur_pre; // best short-mark run in this block

    // one-block-delayed validation
    bool have_pend;
    bool pend_valid80;
    uint8_t pend_bits[TPWM_FRAME_BITS];
    uint16_t pend_pre;
    uint16_t before_pre; // preamble run of the block before pending
};

SUBGHZ_ASSERT_DECODER_COMMON_LAYOUT(SubGhzProtocolDecoderToyotaPwm);

static const SubGhzBlockConst subghz_protocol_toyota_pwm_const = {
    .te_short = TPWM_MARK_SHORT,
    .te_long = TPWM_MARK_LONG,
    .te_delta = TPWM_MARK_DELTA,
    .min_count_bit_for_found = TPWM_FRAME_BITS,
};

// longest run i where bits[i] == bits[i+32] (the family's R-repeated-at-32 invariant)
static int tpwm_self_repeat(const uint8_t* b) {
    int best = 0, run = 0;
    for(int i = 0; i < TPWM_FRAME_BITS - TPWM_SELFREP_D; i++) {
        if(b[i] == b[i + TPWM_SELFREP_D]) {
            run++;
            if(run > best) best = run;
        } else {
            run = 0;
        }
    }
    return best;
}

static void tpwm_emit(SubGhzProtocolDecoderToyotaPwm* instance, const uint8_t* b) {
    uint64_t data = 0;
    for(int i = 0; i < 64; i++) data = (data << 1) | b[i];
    uint32_t d2 = 0;
    for(int i = 64; i < TPWM_FRAME_BITS; i++) d2 = (d2 << 1) | b[i];

    instance->decoder.decode_data = data;
    instance->decoder.decode_count_bit = TPWM_FRAME_BITS;
    instance->generic.data = data;
    instance->generic.data_2 = d2;
    instance->generic.data_count_bit = TPWM_FRAME_BITS;
    instance->generic.serial = 0; // encrypted: no cleartext fields
    instance->generic.btn = 0;
    instance->generic.cnt = 0;

    if(instance->base.callback)
        instance->base.callback(&instance->base, instance->base.context);
}

// Finalize the just-collected block, validate the PENDING (previous) block using
// this one as its "next", then shift pending <- current.
static void tpwm_finalize_block(SubGhzProtocolDecoderToyotaPwm* instance) {
    // Match the verified reference: a data candidate is a block of 80..82 symbols
    // (payload = first 80); the structural gate (preamble + 2x repeat + R@32), not a
    // per-symbol "clean" flag, is what rejects noise.
    bool cur_valid80 =
        (instance->cur_n >= TPWM_FRAME_BITS) && (instance->cur_n <= TPWM_FRAME_BITS + 2);

    if(instance->have_pend && instance->pend_valid80) {
        bool rep_ok =
            cur_valid80 && (memcmp(instance->cur_bits, instance->pend_bits, TPWM_FRAME_BITS) == 0);
        bool pre_ok = (instance->pend_pre >= TPWM_MIN_PREAMBLE) ||
                      (instance->before_pre >= TPWM_MIN_PREAMBLE);
        bool selfrep_ok = tpwm_self_repeat(instance->pend_bits) >= TPWM_SELFREP_MIN;
        if(rep_ok && pre_ok && selfrep_ok) {
            tpwm_emit(instance, instance->pend_bits);
        }
    }

    instance->before_pre = instance->have_pend ? instance->pend_pre : 0;
    instance->pend_valid80 = cur_valid80;
    instance->pend_pre = instance->cur_pre;
    if(cur_valid80) memcpy(instance->pend_bits, instance->cur_bits, TPWM_FRAME_BITS);
    instance->have_pend = true;

    instance->cur_n = 0;
    instance->cur_clean = true;
    instance->cur_run = 0;
    instance->cur_pre = 0;
    instance->have_mark = false;
}

void* subghz_protocol_decoder_toyota_pwm_alloc(SubGhzEnvironment* environment) {
    UNUSED(environment);
    SubGhzProtocolDecoderToyotaPwm* instance = malloc(sizeof(SubGhzProtocolDecoderToyotaPwm));
    instance->base.protocol = &subghz_protocol_toyota_pwm;
    instance->generic.protocol_name = instance->base.protocol->name;
    subghz_protocol_decoder_toyota_pwm_reset(instance);
    return instance;
}

void subghz_protocol_decoder_toyota_pwm_free(void* context) {
    furi_assert(context);
    free(context);
}

void subghz_protocol_decoder_toyota_pwm_reset(void* context) {
    furi_assert(context);
    SubGhzProtocolDecoderToyotaPwm* instance = context;
    instance->mark_dur = 0;
    instance->have_mark = false;
    instance->cur_n = 0;
    instance->cur_clean = true;
    instance->cur_run = 0;
    instance->cur_pre = 0;
    instance->have_pend = false;
    instance->pend_valid80 = false;
    instance->pend_pre = 0;
    instance->before_pre = 0;
}

void subghz_protocol_decoder_toyota_pwm_feed(void* context, bool level, uint32_t duration) {
    furi_assert(context);
    SubGhzProtocolDecoderToyotaPwm* instance = context;

    if(level) {
        instance->mark_dur = duration; // MARK (HIGH)
        instance->have_mark = true;
        return;
    }

    // GAP (LOW)
    bool is_sync = (duration > TPWM_SYNC_GAP);

    if(instance->have_mark) {
        uint32_t m = instance->mark_dur;
        int bit = -1;
        if(DURATION_DIFF(m, subghz_protocol_toyota_pwm_const.te_short) <=
           subghz_protocol_toyota_pwm_const.te_delta)
            bit = 0;
        else if(
            DURATION_DIFF(m, subghz_protocol_toyota_pwm_const.te_long) <=
            subghz_protocol_toyota_pwm_const.te_delta)
            bit = 1;

        bool gap_normal = (duration >= TPWM_GAP_MIN && duration <= TPWM_GAP_MAX);

        if(bit < 0) {
            instance->cur_clean = false; // invalid mark
            instance->cur_run = 0;
        } else {
            if(instance->cur_n < TPWM_CUR_CAP) instance->cur_bits[instance->cur_n++] = (uint8_t)bit;
            if(!gap_normal && !is_sync) instance->cur_clean = false;
            if(bit == 0 && gap_normal) {
                instance->cur_run++;
                if(instance->cur_run > instance->cur_pre) instance->cur_pre = instance->cur_run;
            } else {
                instance->cur_run = 0;
            }
        }
        instance->have_mark = false;
    }

    if(is_sync) tpwm_finalize_block(instance);
}

uint8_t subghz_protocol_decoder_toyota_pwm_get_hash_data(void* context) {
    furi_assert(context);
    SubGhzProtocolDecoderToyotaPwm* instance = context;
    return subghz_protocol_blocks_get_hash_data(
        &instance->decoder, (instance->decoder.decode_count_bit / 8) + 1);
}

SubGhzProtocolStatus subghz_protocol_decoder_toyota_pwm_serialize(
    void* context,
    FlipperFormat* flipper_format,
    SubGhzRadioPreset* preset) {
    furi_assert(context);
    SubGhzProtocolDecoderToyotaPwm* instance = context;
    SubGhzProtocolStatus ret =
        subghz_block_generic_serialize(&instance->generic, flipper_format, preset);
    if(ret == SubGhzProtocolStatusOk) {
        uint32_t d2 = (uint32_t)instance->generic.data_2; // low 16 payload bits
        flipper_format_write_uint32(flipper_format, "Data2", &d2, 1);
    }
    return ret;
}

SubGhzProtocolStatus
    subghz_protocol_decoder_toyota_pwm_deserialize(void* context, FlipperFormat* flipper_format) {
    furi_assert(context);
    SubGhzProtocolDecoderToyotaPwm* instance = context;
    SubGhzProtocolStatus ret = subghz_block_generic_deserialize_check_count_bit(
        &instance->generic, flipper_format, TPWM_FRAME_BITS);
    if(ret != SubGhzProtocolStatusOk) return ret;
    uint32_t d2 = 0;
    flipper_format_rewind(flipper_format);
    if(flipper_format_read_uint32(flipper_format, "Data2", &d2, 1)) instance->generic.data_2 = d2;
    return SubGhzProtocolStatusOk;
}

void subghz_protocol_decoder_toyota_pwm_get_string(void* context, FuriString* output) {
    furi_assert(context);
    SubGhzProtocolDecoderToyotaPwm* instance = context;
    // get_string offloaded to the SD .fal (decode_toyota_pwm) to reclaim firmware flash.
    const SubGhzDecodeInput input = {
        .decoder = context,
        .generic = &instance->generic,
        .extra = NULL,
        .extra_count = 0,
        .aux = NULL,
    };
    subghz_decode_plugin_get_string(instance->generic.protocol_name, &input, output);
}

// DECODE-ONLY: no encoder (payload encrypted; replay = built-in RAW send).
const SubGhzProtocolDecoder subghz_protocol_toyota_pwm_decoder = {
    .alloc = subghz_protocol_decoder_toyota_pwm_alloc,
    .free = subghz_protocol_decoder_toyota_pwm_free,
    .feed = subghz_protocol_decoder_toyota_pwm_feed,
    .reset = subghz_protocol_decoder_toyota_pwm_reset,
    .get_hash_data = subghz_protocol_decoder_toyota_pwm_get_hash_data,
    .serialize = subghz_protocol_decoder_toyota_pwm_serialize,
    .deserialize = subghz_protocol_decoder_toyota_pwm_deserialize,
    .get_string = subghz_protocol_decoder_toyota_pwm_get_string,
};

const SubGhzProtocol subghz_protocol_toyota_pwm = {
    .name = SUBGHZ_PROTOCOL_TOYOTA_PWM_NAME,
    .type = SubGhzProtocolTypeDynamic,
    .flag = SubGhzProtocolFlag_433 | SubGhzProtocolFlag_AM | SubGhzProtocolFlag_Decodable |
            SubGhzProtocolFlag_Load | SubGhzProtocolFlag_Save,
    .decoder = &subghz_protocol_toyota_pwm_decoder,
    .encoder = NULL,
};
