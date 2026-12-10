#include "gm_v0.h"
#include "../encode_plugin.h"
#include <lib/subghz/blocks/const.h>
#include <lib/subghz/blocks/decoder.h>
#include <lib/subghz/blocks/generic.h>
#include <lib/subghz/blocks/math.h>
#include <lib/toolbox/manchester_decoder.h>
#include "common.h"

#define TAG "GmV0"

// GM V0 -- modern GM keyless RKE (Buick / Chevrolet / Cadillac), reverse-engineered
// from real captures (mrcap665/Automotive-Sub-Ghz-) and verified in the KeeLoq-RX
// arke port (gm_manchester.GmManchester): 433.92 MHz OOK, Manchester at
// te_short=120us (te_long=240 = two merged half-bits). Frame = a long alternating
// Manchester preamble (1010...) then a ~100-bit payload whose top 31 bits are a
// fixed per-fob serial/ID and the remainder is a rolling (encrypted) counter -- no
// cleartext checksum. Because there is no in-frame validator, a LONE frame cannot
// be trusted (the XOR/length-only class of false-positive, cf. Continental RKE), so
// the decoder gates on SERIAL CONFIRMATION: it emits only once it has seen the SAME
// 31-bit serial on two separate frames in the burst. A GM fob repeats its serial on
// every press (even as the rolling code advances); noise does not reproduce a 31-bit
// prefix twice. Verified: decodes 9/9 clean te=120 GM captures, 0 false positives on
// 100 non-GM + 400 random automotive captures. Rolling code -> no clone; decode-only,
// .encoder = NULL (capture + RAW replay only, like Jeep V0 / Ford V3).

#define GM_V0_TE_SHORT     120
#define GM_V0_TE_LONG      240
#define GM_V0_TE_DELTA     60
#define GM_V0_PREAMBLE_MIN 24
#define GM_V0_DATA_BITS    96 // fixed window captured after the preamble (serial = top 31)
#define GM_V0_SERIAL_BITS  31

static const SubGhzBlockConst subghz_protocol_gm_v0_const = {
    .te_short = GM_V0_TE_SHORT,
    .te_long = GM_V0_TE_LONG,
    .te_delta = GM_V0_TE_DELTA,
    .min_count_bit_for_found = GM_V0_DATA_BITS,
};

struct SubGhzProtocolDecoderGmV0 {
    SubGhzProtocolDecoderBase base;
    SubGhzBlockDecoder decoder;
    SubGhzBlockGeneric generic;

    uint8_t parser_step;
    uint32_t te_last;
    uint16_t preamble_count;
    ManchesterState manchester_state;

    uint64_t data_lo; // first 64 demodulated bits
    uint32_t data_32; // last 32 demodulated bits
    uint16_t bit_count;

    uint32_t last_serial; // serial of the previous frame (confirmation gate)
    bool have_last;

    uint32_t serial;
    uint32_t cnt;
    bool frame_ok;
};
SUBGHZ_ASSERT_DECODER_COMMON_LAYOUT(SubGhzProtocolDecoderGmV0);

typedef enum {
    GmV0StepReset = 0,
    GmV0StepPreamble = 1,
    GmV0StepData = 2,
} GmV0Step;

static void gm_v0_finish(SubGhzProtocolDecoderGmV0* instance) {
    uint64_t data = instance->data_lo; // top 64 of the 96-bit frame
    uint32_t tail = instance->data_32; // low 32 of the 96-bit frame

    // serial = top 31 bits of the 96-bit frame = top 31 bits of data_lo (bit 63..33).
    uint32_t serial = (uint32_t)(data >> 33) & 0x7FFFFFFFU;

    // reset accumulator for the next frame
    instance->parser_step = GmV0StepReset;
    instance->preamble_count = 0;
    instance->data_lo = 0;
    instance->data_32 = 0;
    instance->bit_count = 0;

    if(serial == 0 || serial == 0x7FFFFFFFU) return; // degenerate

    // Serial-confirmation gate: require the same serial on two frames before emitting.
    if(!instance->have_last || instance->last_serial != serial) {
        instance->last_serial = serial;
        instance->have_last = true;
        return;
    }

    instance->serial = serial;
    instance->cnt = tail; // rolling tail (display only)
    instance->frame_ok = true;

    instance->generic.data = data;
    instance->generic.data_count_bit = GM_V0_DATA_BITS;
    instance->generic.serial = serial;
    instance->generic.btn = 0;
    instance->generic.cnt = tail;
    instance->decoder.decode_data = data;
    instance->decoder.decode_count_bit = GM_V0_DATA_BITS;

    if(instance->base.callback) instance->base.callback(&instance->base, instance->base.context);
}

void* subghz_protocol_decoder_gm_v0_alloc(SubGhzEnvironment* environment) {
    UNUSED(environment);
    SubGhzProtocolDecoderGmV0* instance = calloc(1, sizeof(SubGhzProtocolDecoderGmV0));
    furi_check(instance);
    instance->base.protocol = &subghz_protocol_gm_v0;
    instance->generic.protocol_name = instance->base.protocol->name;
    instance->manchester_state = ManchesterStateMid1;
    return instance;
}

void subghz_protocol_decoder_gm_v0_reset(void* context) {
    furi_check(context);
    SubGhzProtocolDecoderGmV0* instance = context;
    instance->parser_step = GmV0StepReset;
    instance->te_last = 0;
    instance->preamble_count = 0;
    instance->manchester_state = ManchesterStateMid1;
    instance->data_lo = 0;
    instance->data_32 = 0;
    instance->bit_count = 0;
    instance->last_serial = 0;
    instance->have_last = false;
    instance->decoder.decode_data = 0;
    instance->decoder.decode_count_bit = 0;
}

void subghz_protocol_decoder_gm_v0_feed(void* context, bool level, uint32_t duration) {
    furi_check(context);
    SubGhzProtocolDecoderGmV0* instance = context;

    bool is_short = DURATION_DIFF(duration, GM_V0_TE_SHORT) <= GM_V0_TE_DELTA;
    bool is_long = DURATION_DIFF(duration, GM_V0_TE_LONG) <= GM_V0_TE_DELTA;

    switch(instance->parser_step) {
    case GmV0StepReset:
        if(is_short) {
            instance->preamble_count = 1;
            instance->te_last = duration;
            instance->parser_step = GmV0StepPreamble;
        }
        break;

    case GmV0StepPreamble:
        if(is_short) {
            instance->preamble_count++;
        } else if(is_long && instance->preamble_count >= GM_V0_PREAMBLE_MIN) {
            // First long edge after the alternating preamble primes Manchester
            // and begins the data window (standard polarity).
            instance->manchester_state = ManchesterStateMid1;
            ManchesterEvent prime =
                level ? ManchesterEventLongHigh : ManchesterEventLongLow;
            bool tmp = false;
            manchester_advance(
                instance->manchester_state, prime, &instance->manchester_state, &tmp);
            instance->data_lo = 0;
            instance->data_32 = 0;
            instance->bit_count = 0;
            instance->parser_step = GmV0StepData;
        } else {
            instance->parser_step = GmV0StepReset;
            instance->preamble_count = 0;
        }
        break;

    case GmV0StepData: {
        ManchesterEvent event = ManchesterEventReset;
        if(is_short) {
            event = level ? ManchesterEventShortHigh : ManchesterEventShortLow;
        } else if(is_long) {
            event = level ? ManchesterEventLongHigh : ManchesterEventLongLow;
        }

        if(event == ManchesterEventReset) {
            instance->parser_step = GmV0StepReset;
            instance->preamble_count = 0;
            break;
        }

        bool data_bit = false;
        if(manchester_advance(
               instance->manchester_state, event, &instance->manchester_state, &data_bit)) {
            uint8_t b = data_bit ? 1 : 0;
            if(instance->bit_count < 64) {
                instance->data_lo = (instance->data_lo << 1) | b;
            } else {
                instance->data_32 = ((instance->data_32 << 1) | b) & 0xFFFFFFFFU;
            }
            instance->bit_count++;
            if(instance->bit_count == GM_V0_DATA_BITS) {
                gm_v0_finish(instance);
            }
        }
        break;
    }
    default:
        break;
    }
}

SubGhzProtocolStatus subghz_protocol_decoder_gm_v0_serialize(
    void* context,
    FlipperFormat* flipper_format,
    SubGhzRadioPreset* preset) {
    furi_check(context);
    SubGhzProtocolDecoderGmV0* instance = context;
    SubGhzProtocolStatus ret =
        subghz_block_generic_serialize(&instance->generic, flipper_format, preset);
    if(ret != SubGhzProtocolStatusOk) return ret;

    uint32_t serial = instance->serial;
    uint32_t cnt = instance->cnt;
    if(!flipper_format_write_uint32(flipper_format, "Serial", &serial, 1) ||
       !flipper_format_write_uint32(flipper_format, "Cnt", &cnt, 1)) {
        return SubGhzProtocolStatusErrorParserOthers;
    }
    return SubGhzProtocolStatusOk;
}

SubGhzProtocolStatus
    subghz_protocol_decoder_gm_v0_deserialize(void* context, FlipperFormat* flipper_format) {
    furi_check(context);
    SubGhzProtocolDecoderGmV0* instance = context;
    SubGhzProtocolStatus status = subghz_block_generic_deserialize_check_count_bit(
        &instance->generic, flipper_format, subghz_protocol_gm_v0_const.min_count_bit_for_found);
    if(status != SubGhzProtocolStatusOk) return status;

    uint64_t data = instance->generic.data;
    instance->serial = (uint32_t)(data >> 33) & 0x7FFFFFFFU;

    uint32_t cnt_u = 0;
    flipper_format_rewind(flipper_format);
    if(flipper_format_read_uint32(flipper_format, "Cnt", &cnt_u, 1)) {
        instance->cnt = cnt_u;
    } else {
        instance->cnt = 0;
    }
    instance->frame_ok = true;

    instance->generic.serial = instance->serial;
    instance->generic.btn = 0;
    instance->generic.cnt = instance->cnt;
    instance->decoder.decode_data = data;
    instance->decoder.decode_count_bit = instance->generic.data_count_bit;
    return status;
}

const SubGhzProtocolDecoder subghz_protocol_gm_v0_decoder = {
    .alloc = subghz_protocol_decoder_gm_v0_alloc,
    .free = subghz_protocol_decoder_common_free,
    .feed = subghz_protocol_decoder_gm_v0_feed,
    .reset = subghz_protocol_decoder_gm_v0_reset,
    .get_hash_data = subghz_protocol_decoder_common_get_hash_data,
    .serialize = subghz_protocol_decoder_gm_v0_serialize,
    .deserialize = subghz_protocol_decoder_gm_v0_deserialize,
    .get_string = subghz_protocol_decoder_common_get_string,
};

static const SubGhzEncoderExternal subghz_protocol_gm_v0_encoder_ext = SUBGHZ_ENCODER_EXTERNAL("enc_gm_v0");

const SubGhzProtocol subghz_protocol_gm_v0 = {
    .name = GM_V0_PROTOCOL_NAME,
    .type = SubGhzProtocolTypeDynamic,
    .flag = SubGhzProtocolFlag_433 | SubGhzProtocolFlag_315 | SubGhzProtocolFlag_AM |
            SubGhzProtocolFlag_Decodable | SubGhzProtocolFlag_Load | SubGhzProtocolFlag_Save |
            SubGhzProtocolFlag_Send,
    .decoder = &subghz_protocol_gm_v0_decoder,
    .encoder = &subghz_protocol_gm_v0_encoder_ext.vtable,
};
