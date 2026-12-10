/* enc_honda_v8.fal : SD encoder for honda_v8 (Valkyrie2.0 2026-12-03).
 *
 * Decode-only (32-bit KeeLoq ciphertext encrypted upstream, no manufacturer
 * key known for forward re-encryption), so a verbatim replay of
 * generic.data (the 64 meaningful bits -- the decoder's own confirm gate
 * needs 2 identical repeats, which the normal repeat=3 upload cycling
 * already provides) is legitimate.
 *
 * Inverted PWM: only LOW pulses carry timing (bit=0 for a short ~400us
 * LOW, bit=1 for anything longer, up to just under the 2500us sync
 * threshold); HIGH pulses are a pure clock/separator, their duration is
 * never checked at all. The decoder accumulates via "data >>= 1; insert
 * new bit at bit63" over exactly 64 LOW pulses, then bit-reverses the
 * whole 64-bit value to get generic.data -- verified by direct
 * simulation that this means: temporal bit i (i=0..63) must equal
 * generic.data's bit (63-i). Two more LOW pulses (count 64,65) are
 * consumed to reach the 66-bit frame total but never stored (don't
 * care, encoded as short/bit0 here). Finalizes automatically the moment
 * count reaches 66 -- no explicit end marker needed, though a trailing
 * long LOW is still appended to avoid a same-level merge at the
 * repeat-cycle boundary (see enc_lexus_v0.c).
 */
#define subghz_protocol_encoder_common_stop enc_honda_v8__subghz_protocol_encoder_common_stop
#define subghz_protocol_encoder_common_yield enc_honda_v8__subghz_protocol_encoder_common_yield
#define subghz_protocol_encoder_honda_v8_alloc enc_honda_v8__subghz_protocol_encoder_honda_v8_alloc
#define subghz_protocol_encoder_honda_v8_deserialize enc_honda_v8__subghz_protocol_encoder_honda_v8_deserialize
#define subghz_protocol_encoder_honda_v8_free enc_honda_v8__subghz_protocol_encoder_honda_v8_free
#define subghz_protocol_honda_v8 enc_honda_v8__subghz_protocol_honda_v8
#include <lib/subghz/encode_plugin.h>
#include <flipper_application/flipper_application.h>
#include <string.h>
#include <lib/subghz/protocols/honda_v8.h>
#include <lib/subghz/blocks/const.h>
#include <lib/subghz/blocks/decoder.h>
#include <lib/subghz/blocks/encoder.h>
#include <lib/subghz/blocks/generic.h>
#include <lib/subghz/blocks/math.h>
#include <lib/subghz/protocols/common.h>

#define HV8_TE_BASE  400
#define HV8_TE_LONG  900
#define HV8_SYNC     2600
#define HV8_FRAME_BITS 66
#define HV8_UPLOAD_CAP (2 + HV8_FRAME_BITS * 2 + 2)

typedef struct SubGhzProtocolEncoderHondaV8 {
    SubGhzProtocolEncoderBase base;
    SubGhzProtocolBlockEncoder encoder;
    SubGhzBlockGeneric generic;
} SubGhzProtocolEncoderHondaV8;

void* subghz_protocol_encoder_honda_v8_alloc(SubGhzEnvironment* environment) {
    UNUSED(environment);
    SubGhzProtocolEncoderHondaV8* instance = malloc(sizeof(SubGhzProtocolEncoderHondaV8));
    instance->base.protocol = &subghz_protocol_honda_v8;
    instance->generic.protocol_name = instance->base.protocol->name;
    instance->encoder.upload = malloc(HV8_UPLOAD_CAP * sizeof(LevelDuration));
    instance->encoder.is_running = false;
    return instance;
}

void subghz_protocol_encoder_honda_v8_free(void* context) {
    furi_assert(context);
    SubGhzProtocolEncoderHondaV8* instance = context;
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
    subghz_protocol_encoder_honda_v8_deserialize(void* context, FlipperFormat* flipper_format) {
    { /* Valkyrie mismatch protection: reject a .sub whose Protocol != this encoder */
        FuriString* _ff_proto = furi_string_alloc();
        flipper_format_rewind(flipper_format);
        bool _ff_match = flipper_format_read_string(flipper_format, "Protocol", _ff_proto) &&
                         furi_string_equal(_ff_proto, ((SubGhzProtocolEncoderBase*)context)->protocol->name);
        furi_string_free(_ff_proto);
        if(!_ff_match) return SubGhzProtocolStatusError;
    }

    furi_assert(context);
    SubGhzProtocolEncoderHondaV8* instance = context;
    SubGhzProtocolStatus ret = SubGhzProtocolStatusError;

    do {
        flipper_format_rewind(flipper_format);
        ret = subghz_block_generic_deserialize(&instance->generic, flipper_format);
        if(ret != SubGhzProtocolStatusOk) break;

        if(instance->generic.data_count_bit != HV8_FRAME_BITS) {
            ret = SubGhzProtocolStatusErrorParserBitCount;
            break;
        }

        uint64_t raw = instance->generic.data;

        size_t index = 0;

        /* Leading sync to satisfy Reset->Data. */
        instance->encoder.upload[index++] = level_duration_make(false, HV8_SYNC);

        for(int i = 0; i < HV8_FRAME_BITS; i++) {
            bool bit = (i < 64) ? (((raw >> (63 - i)) & 1) != 0) : false; /* last 2: don't care */
            instance->encoder.upload[index++] = level_duration_make(true, HV8_TE_BASE);
            instance->encoder.upload[index++] = level_duration_make(false, bit ? HV8_TE_LONG : HV8_TE_BASE);
        }

        /* Trailing long LOW: avoids a same-level merge at the repeat-cycle
         * boundary (see enc_lexus_v0.c) -- also doubles as the next
         * cycle's own leading sync if adjacent. */
        instance->encoder.upload[index++] = level_duration_make(true, HV8_TE_BASE);
        instance->encoder.upload[index++] = level_duration_make(false, HV8_SYNC);

        instance->encoder.size_upload = index;
        instance->encoder.front = 0;
        instance->encoder.repeat = 3;
        instance->encoder.is_running = true;

        ret = SubGhzProtocolStatusOk;
    } while(false);

    return ret;
}

static const SubGhzProtocolEncoder enc_honda_v8_vt = {
    .alloc = subghz_protocol_encoder_honda_v8_alloc,
    .free = subghz_protocol_encoder_honda_v8_free,
    .deserialize = subghz_protocol_encoder_honda_v8_deserialize,
    .stop = subghz_protocol_encoder_common_stop,
    .yield = subghz_protocol_encoder_common_yield,
};

/* Plugin-local protocol object: encoder alloc points base.protocol here. */
const SubGhzProtocol subghz_protocol_honda_v8 = {
    .name = HONDA_V8_PROTOCOL_NAME,
    .type = SubGhzProtocolTypeDynamic,
    .flag = SubGhzProtocolFlag_433 | SubGhzProtocolFlag_315 | SubGhzProtocolFlag_AM |
            SubGhzProtocolFlag_Decodable | SubGhzProtocolFlag_Load | SubGhzProtocolFlag_Save |
            SubGhzProtocolFlag_Send,
    .decoder = NULL,
    .encoder = &enc_honda_v8_vt,
};

static const SubGhzEncodePluginEntry enc_honda_v8_entry = {.name = HONDA_V8_PROTOCOL_NAME, .encoder = &enc_honda_v8_vt};
static const FlipperAppPluginDescriptor enc_honda_v8_descriptor = {.appid = SUBGHZ_ENCODE_PLUGIN_APP_ID, .ep_api_version = SUBGHZ_ENCODE_PLUGIN_API_VERSION, .entry_point = &enc_honda_v8_entry};
const FlipperAppPluginDescriptor* enc_honda_v8_ep(void) { return &enc_honda_v8_descriptor; }
