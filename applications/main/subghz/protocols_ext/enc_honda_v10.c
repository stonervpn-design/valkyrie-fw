/* enc_honda_v10.fal : SD encoder for honda_v10 (Valkyrie2.0 2026-12-03).
 *
 * Decode-only (32-bit "tail" MAC, no manufacturer key to forge from), so
 * a verbatim replay of the captured 96-bit frame (generic.data = bytes
 * 0..7, "Tail" = bytes 8..11) is legitimate.
 *
 * Verified by direct simulation: unlike enc_honda_v9.c's fixed->110
 * shortcut, this decoder's preamble/data boundary is found by a general
 * rule with no special-casing for long preambles -- a run of >=20
 * alternating half-bits ("alt_end") followed by a skip-loop that
 * consumes any FURTHER repeated half-bits before pairing begins. A
 * clean, minimal construction needs no extra "break" marker at all: a
 * plain N-half-bit alternating preamble, phased (by choosing its
 * starting value) so its LAST half-bit (position N-1) already equals
 * bit 0's own first half-bit value (h0 = !bit0, i.e. 0 if bit0=1, 1 if
 * bit0=0). That single coincidental repeat (preamble's last half-bit vs
 * bit 0's first half-bit) is exactly the "run ends" trigger alt_end
 * needs, and since bit 0's own pair always has h0!=h1 by construction,
 * the skip-loop stops immediately without consuming anything -- pairing
 * begins exactly at bit 0 with no offset error. (0,1)->bit=1, (1,0)->
 * bit=0, same as enc_honda_v9.c. A trailing invalid-duration pulse ends
 * the sequence and triggers decode.
 */
#define subghz_protocol_encoder_common_stop enc_honda_v10__subghz_protocol_encoder_common_stop
#define subghz_protocol_encoder_common_yield enc_honda_v10__subghz_protocol_encoder_common_yield
#define subghz_protocol_encoder_honda_v10_alloc enc_honda_v10__subghz_protocol_encoder_honda_v10_alloc
#define subghz_protocol_encoder_honda_v10_deserialize enc_honda_v10__subghz_protocol_encoder_honda_v10_deserialize
#define subghz_protocol_encoder_honda_v10_free enc_honda_v10__subghz_protocol_encoder_honda_v10_free
#define subghz_protocol_honda_v10 enc_honda_v10__subghz_protocol_honda_v10
#include <lib/subghz/encode_plugin.h>
#include <flipper_application/flipper_application.h>
#include <string.h>
#include <lib/subghz/protocols/honda_v10.h>
#include <lib/subghz/blocks/const.h>
#include <lib/subghz/blocks/decoder.h>
#include <lib/subghz/blocks/encoder.h>
#include <lib/subghz/blocks/generic.h>
#include <lib/subghz/blocks/math.h>
#include <lib/subghz/protocols/common.h>

#define HV10_TS       104
#define HV10_PRE_HB   40
#define HV10_FRAME_BITS 96
#define HV10_TRIGGER  5000
#define HV10_UPLOAD_CAP (HV10_PRE_HB + HV10_FRAME_BITS * 2 + 2)

typedef struct SubGhzProtocolEncoderHondaV10 {
    SubGhzProtocolEncoderBase base;
    SubGhzProtocolBlockEncoder encoder;
    SubGhzBlockGeneric generic;
} SubGhzProtocolEncoderHondaV10;

void* subghz_protocol_encoder_honda_v10_alloc(SubGhzEnvironment* environment) {
    UNUSED(environment);
    SubGhzProtocolEncoderHondaV10* instance = malloc(sizeof(SubGhzProtocolEncoderHondaV10));
    instance->base.protocol = &subghz_protocol_honda_v10;
    instance->generic.protocol_name = instance->base.protocol->name;
    instance->encoder.upload = malloc(HV10_UPLOAD_CAP * sizeof(LevelDuration));
    instance->encoder.is_running = false;
    return instance;
}

void subghz_protocol_encoder_honda_v10_free(void* context) {
    furi_assert(context);
    SubGhzProtocolEncoderHondaV10* instance = context;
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
    subghz_protocol_encoder_honda_v10_deserialize(void* context, FlipperFormat* flipper_format) {
    { /* Valkyrie mismatch protection: reject a .sub whose Protocol != this encoder */
        FuriString* _ff_proto = furi_string_alloc();
        flipper_format_rewind(flipper_format);
        bool _ff_match = flipper_format_read_string(flipper_format, "Protocol", _ff_proto) &&
                         furi_string_equal(_ff_proto, ((SubGhzProtocolEncoderBase*)context)->protocol->name);
        furi_string_free(_ff_proto);
        if(!_ff_match) return SubGhzProtocolStatusError;
    }

    furi_assert(context);
    SubGhzProtocolEncoderHondaV10* instance = context;
    SubGhzProtocolStatus ret = SubGhzProtocolStatusError;

    do {
        flipper_format_rewind(flipper_format);
        ret = subghz_block_generic_deserialize(&instance->generic, flipper_format);
        if(ret != SubGhzProtocolStatusOk) break;

        if(instance->generic.data_count_bit != HV10_FRAME_BITS) {
            ret = SubGhzProtocolStatusErrorParserBitCount;
            break;
        }

        uint32_t tail = 0;
        flipper_format_rewind(flipper_format);
        flipper_format_read_uint32(flipper_format, "Tail", &tail, 1);
        uint64_t head = instance->generic.data; /* 64-bit, bytes 0..7 */

        size_t index = 0;

        bool bit0 = ((head >> 63) & 1) != 0;
        bool h0_data = !bit0; /* bit=1 -> h0=0 ; bit=0 -> h0=1 */

        /* Phase the preamble so its last half-bit (position PRE_HB-1)
         * equals h0_data. */
        bool start_val = ((HV10_PRE_HB - 1) % 2 == 0) ? h0_data : !h0_data;
        bool plevel = start_val;
        for(int i = 0; i < HV10_PRE_HB; i++) {
            instance->encoder.upload[index++] = level_duration_make(plevel, HV10_TS);
            plevel = !plevel;
        }

        for(int i = 0; i < HV10_FRAME_BITS; i++) {
            bool bit = (i < 64) ? (((head >> (63 - i)) & 1) != 0)
                                 : (((tail >> (31 - (i - 64))) & 1) != 0);
            if(bit) {
                instance->encoder.upload[index++] = level_duration_make(false, HV10_TS);
                instance->encoder.upload[index++] = level_duration_make(true, HV10_TS);
            } else {
                instance->encoder.upload[index++] = level_duration_make(true, HV10_TS);
                instance->encoder.upload[index++] = level_duration_make(false, HV10_TS);
            }
        }

        /* Trailing invalid-duration pulse: triggers decode. */
        instance->encoder.upload[index++] = level_duration_make(true, HV10_TRIGGER);

        instance->encoder.size_upload = index;
        instance->encoder.front = 0;
        instance->encoder.repeat = 3;
        instance->encoder.is_running = true;

        ret = SubGhzProtocolStatusOk;
    } while(false);

    return ret;
}

static const SubGhzProtocolEncoder enc_honda_v10_vt = {
    .alloc = subghz_protocol_encoder_honda_v10_alloc,
    .free = subghz_protocol_encoder_honda_v10_free,
    .deserialize = subghz_protocol_encoder_honda_v10_deserialize,
    .stop = subghz_protocol_encoder_common_stop,
    .yield = subghz_protocol_encoder_common_yield,
};

/* Plugin-local protocol object: encoder alloc points base.protocol here. */
const SubGhzProtocol subghz_protocol_honda_v10 = {
    .name = HONDA_V10_PROTOCOL_NAME,
    .type = SubGhzProtocolTypeDynamic,
    .flag = SubGhzProtocolFlag_433 | SubGhzProtocolFlag_315 | SubGhzProtocolFlag_FM |
            SubGhzProtocolFlag_Decodable | SubGhzProtocolFlag_Load | SubGhzProtocolFlag_Save |
            SubGhzProtocolFlag_Send,
    .decoder = NULL,
    .encoder = &enc_honda_v10_vt,
};

static const SubGhzEncodePluginEntry enc_honda_v10_entry = {.name = HONDA_V10_PROTOCOL_NAME, .encoder = &enc_honda_v10_vt};
static const FlipperAppPluginDescriptor enc_honda_v10_descriptor = {.appid = SUBGHZ_ENCODE_PLUGIN_APP_ID, .ep_api_version = SUBGHZ_ENCODE_PLUGIN_API_VERSION, .entry_point = &enc_honda_v10_entry};
const FlipperAppPluginDescriptor* enc_honda_v10_ep(void) { return &enc_honda_v10_descriptor; }
