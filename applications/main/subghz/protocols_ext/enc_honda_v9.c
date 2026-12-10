/* enc_honda_v9.fal : SD encoder for honda_v9 (Valkyrie2.0 2026-12-03).
 *
 * Decode-only (32-bit "fingerprint" + checksum structural gate, no
 * manufacturer key to forge from), so a verbatim replay of the captured
 * 112-bit frame (generic.data = bytes 0..7, TailHi/TailLo = bytes 8..13)
 * is legitimate.
 *
 * Verified by direct simulation (not merely derived): the decoder finds
 * the preamble/data boundary by scanning for the first point the
 * half-bit stream stops strictly alternating ("alt_end"), but when
 * alt_end>=PRE_CYC*2(110) it UNCONDITIONALLY fixes the pairing start at
 * exactly half-bit 110, regardless of what the real alt_end value is --
 * so a plain 110-half-bit alternating preamble is sufficient; nothing
 * about the data that follows can disturb that fixed alignment. From
 * there, fixed-stride (non-overlapping, no resync) pairs decode each
 * bit: (0,1)->bit=1, (1,0)->bit=0. Because pairing never re-examines the
 * boundary BETWEEN two adjacent pairs, two consecutive same-level half-
 * bits there are harmless even if the test harness merges them into one
 * physical LONG pulse -- a merged same-level LONG expands back to the
 * same two identical half-bit samples a long pulse always would, so the
 * decoded bit sequence is unaffected (unlike the Manchester-state-machine
 * protocols, where such a merge is destructive -- see enc_lexus_v0.c).
 * Each half-bit is therefore emitted as its own plain SHORT pulse with
 * no alternation bookkeeping needed. A trailing pulse of invalid
 * duration ends the sequence and triggers decode.
 */
#define subghz_protocol_encoder_common_stop enc_honda_v9__subghz_protocol_encoder_common_stop
#define subghz_protocol_encoder_common_yield enc_honda_v9__subghz_protocol_encoder_common_yield
#define subghz_protocol_encoder_honda_v9_alloc enc_honda_v9__subghz_protocol_encoder_honda_v9_alloc
#define subghz_protocol_encoder_honda_v9_deserialize enc_honda_v9__subghz_protocol_encoder_honda_v9_deserialize
#define subghz_protocol_encoder_honda_v9_free enc_honda_v9__subghz_protocol_encoder_honda_v9_free
#define subghz_protocol_honda_v9 enc_honda_v9__subghz_protocol_honda_v9
#include <lib/subghz/encode_plugin.h>
#include <flipper_application/flipper_application.h>
#include <string.h>
#include <lib/subghz/protocols/honda_v9.h>
#include <lib/subghz/blocks/const.h>
#include <lib/subghz/blocks/decoder.h>
#include <lib/subghz/blocks/encoder.h>
#include <lib/subghz/blocks/generic.h>
#include <lib/subghz/blocks/math.h>
#include <lib/subghz/protocols/common.h>

#define HV9_TS       63
#define HV9_PRE_HB   110
#define HV9_FRAME_BITS 112
#define HV9_TRIGGER  5000
#define HV9_UPLOAD_CAP (HV9_PRE_HB + HV9_FRAME_BITS * 2 + 2)

typedef struct SubGhzProtocolEncoderHondaV9 {
    SubGhzProtocolEncoderBase base;
    SubGhzProtocolBlockEncoder encoder;
    SubGhzBlockGeneric generic;
} SubGhzProtocolEncoderHondaV9;

void* subghz_protocol_encoder_honda_v9_alloc(SubGhzEnvironment* environment) {
    UNUSED(environment);
    SubGhzProtocolEncoderHondaV9* instance = malloc(sizeof(SubGhzProtocolEncoderHondaV9));
    instance->base.protocol = &subghz_protocol_honda_v9;
    instance->generic.protocol_name = instance->base.protocol->name;
    instance->encoder.upload = malloc(HV9_UPLOAD_CAP * sizeof(LevelDuration));
    instance->encoder.is_running = false;
    return instance;
}

void subghz_protocol_encoder_honda_v9_free(void* context) {
    furi_assert(context);
    SubGhzProtocolEncoderHondaV9* instance = context;
    if(instance->encoder.upload) free(instance->encoder.upload);
    free(instance);
}

/* vendored from lib/subghz/protocols/common.c (not exported) */
void subghz_protocol_encoder_common_stop(void* context) {
    SubGhzProtocolEncoderCommon* instance = context;
    instance->encoder.is_running = false;
}

/* vendored from lib/subghz/protocols/common.c (not exported) */
LevelDuration subghz_protocol_encoder_common_yield(void* context) {
    SubGhzProtocolEncoderCommon* instance = context;

    if(instance->encoder.repeat == 0 || !instance->encoder.is_running) {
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

SubGhzProtocolStatus
    subghz_protocol_encoder_honda_v9_deserialize(void* context, FlipperFormat* flipper_format) {
    { /* Valkyrie mismatch protection: reject a .sub whose Protocol != this encoder */
        FuriString* _ff_proto = furi_string_alloc();
        flipper_format_rewind(flipper_format);
        bool _ff_match = flipper_format_read_string(flipper_format, "Protocol", _ff_proto) &&
                         furi_string_equal(_ff_proto, ((SubGhzProtocolEncoderBase*)context)->protocol->name);
        furi_string_free(_ff_proto);
        if(!_ff_match) return SubGhzProtocolStatusError;
    }

    furi_assert(context);
    SubGhzProtocolEncoderHondaV9* instance = context;
    SubGhzProtocolStatus ret = SubGhzProtocolStatusError;

    do {
        flipper_format_rewind(flipper_format);
        ret = subghz_block_generic_deserialize(&instance->generic, flipper_format);
        if(ret != SubGhzProtocolStatusOk) break;

        if(instance->generic.data_count_bit != HV9_FRAME_BITS) {
            ret = SubGhzProtocolStatusErrorParserBitCount;
            break;
        }

        uint32_t tail_hi = 0, tail_lo = 0;
        flipper_format_rewind(flipper_format);
        flipper_format_read_uint32(flipper_format, "TailHi", &tail_hi, 1);
        flipper_format_rewind(flipper_format);
        flipper_format_read_uint32(flipper_format, "TailLo", &tail_lo, 1);
        uint64_t tail = ((uint64_t)tail_hi << 32) | tail_lo; /* 48-bit, bytes 8..13 */
        uint64_t head = instance->generic.data; /* 64-bit, bytes 0..7 */

        size_t index = 0;

        bool plevel = true;
        for(int i = 0; i < HV9_PRE_HB; i++) {
            instance->encoder.upload[index++] = level_duration_make(plevel, HV9_TS);
            plevel = !plevel;
        }

        for(int i = 0; i < HV9_FRAME_BITS; i++) {
            bool bit = (i < 64) ? (((head >> (63 - i)) & 1) != 0)
                                 : (((tail >> (47 - (i - 64))) & 1) != 0);
            if(bit) {
                instance->encoder.upload[index++] = level_duration_make(false, HV9_TS);
                instance->encoder.upload[index++] = level_duration_make(true, HV9_TS);
            } else {
                instance->encoder.upload[index++] = level_duration_make(true, HV9_TS);
                instance->encoder.upload[index++] = level_duration_make(false, HV9_TS);
            }
        }

        /* Trailing invalid-duration pulse: triggers decode. */
        instance->encoder.upload[index++] = level_duration_make(true, HV9_TRIGGER);

        instance->encoder.size_upload = index;
        instance->encoder.front = 0;
        instance->encoder.repeat = 3;
        instance->encoder.is_running = true;

        ret = SubGhzProtocolStatusOk;
    } while(false);

    return ret;
}

static const SubGhzProtocolEncoder enc_honda_v9_vt = {
    .alloc = subghz_protocol_encoder_honda_v9_alloc,
    .free = subghz_protocol_encoder_honda_v9_free,
    .deserialize = subghz_protocol_encoder_honda_v9_deserialize,
    .stop = subghz_protocol_encoder_common_stop,
    .yield = subghz_protocol_encoder_common_yield,
};

/* Plugin-local protocol object: encoder alloc points base.protocol here. */
const SubGhzProtocol subghz_protocol_honda_v9 = {
    .name = HONDA_V9_PROTOCOL_NAME,
    .type = SubGhzProtocolTypeDynamic,
    .flag = SubGhzProtocolFlag_433 | SubGhzProtocolFlag_315 | SubGhzProtocolFlag_FM |
            SubGhzProtocolFlag_Decodable | SubGhzProtocolFlag_Load | SubGhzProtocolFlag_Save |
            SubGhzProtocolFlag_Send,
    .decoder = NULL,
    .encoder = &enc_honda_v9_vt,
};

static const SubGhzEncodePluginEntry enc_honda_v9_entry = {.name = HONDA_V9_PROTOCOL_NAME, .encoder = &enc_honda_v9_vt};
static const FlipperAppPluginDescriptor enc_honda_v9_descriptor = {.appid = SUBGHZ_ENCODE_PLUGIN_APP_ID, .ep_api_version = SUBGHZ_ENCODE_PLUGIN_API_VERSION, .entry_point = &enc_honda_v9_entry};
const FlipperAppPluginDescriptor* enc_honda_v9_ep(void) { return &enc_honda_v9_descriptor; }
