/* enc_nissan_v0.fal : SD encoder for nissan_v0 (Valkyrie2.0 2026-12-03).
 *
 * Decode-only (encrypted 64-bit payload, structural lock only), so a
 * verbatim replay of generic.data is legitimate.
 *
 * The decoder is stateless: every pulse is expanded into 1..4 "half-bit"
 * samples of its own level (duration/~500us buckets), and the flat
 * half-bit stream is paired up (differing pair -> one bit = the SECOND
 * half-bit's value; equal pair -> slip one half-bit and retry) to find
 * a 6-bit sync '110001' with a marker '000010' at offset+48, then reads
 * 64 bits from the sync position.
 *
 * To forge this, build the flat half-bit sequence directly:
 *   - NISSAN_V0_PAD_BITS padding "phantom bits" (pure alternating
 *     1,0,1,0,... half-bits -> every pair differs -> decodes to a run
 *     of 0s, which can never match the sync pattern), just to clear the
 *     decoder's HB_MIN(140) threshold before the real frame.
 *   - then, for each of the 64 real bits (MSB-first from generic.data),
 *     two half-bits: a_i=!bit_i, b_i=bit_i (so pair(a_i,b_i) always
 *     differs and decodes to exactly bit_i, matching "bit=(a==0&&b==1)
 *     ?1:0").
 * Then the WHOLE flat array (padding + data halves) is run-length
 * encoded into physical pulses (consecutive equal half-bits collapse
 * into one pulse of duration = count*~475us) -- this is provably safe
 * here because a_i/b_i always differ within one bit, so the only place
 * two adjacent half-bits can be equal is across a bit boundary where
 * bit_i != bit_{i+1} (b_i == a_{i+1} == bit_i in that case), and that
 * can only ever produce a run of length exactly 2, never more, so no
 * run exceeds the decoder's nh=4 cap.
 *
 * A trailing pulse of invalid duration (>2350us) ends the sequence and
 * immediately triggers nissan_v0_process() without being itself
 * absorbed as a half-bit.
 */
#define subghz_protocol_encoder_common_stop enc_nissan_v0__subghz_protocol_encoder_common_stop
#define subghz_protocol_encoder_common_yield enc_nissan_v0__subghz_protocol_encoder_common_yield
#define subghz_protocol_encoder_nissan_v0_alloc enc_nissan_v0__subghz_protocol_encoder_nissan_v0_alloc
#define subghz_protocol_encoder_nissan_v0_deserialize enc_nissan_v0__subghz_protocol_encoder_nissan_v0_deserialize
#define subghz_protocol_encoder_nissan_v0_free enc_nissan_v0__subghz_protocol_encoder_nissan_v0_free
#define subghz_protocol_nissan_v0 enc_nissan_v0__subghz_protocol_nissan_v0
#include <lib/subghz/encode_plugin.h>
#include <flipper_application/flipper_application.h>
#include <string.h>
#include <lib/subghz/protocols/nissan_v0.h>
#include <lib/subghz/blocks/const.h>
#include <lib/subghz/blocks/decoder.h>
#include <lib/subghz/blocks/encoder.h>
#include <lib/subghz/blocks/generic.h>
#include <lib/subghz/blocks/math.h>
#include <lib/subghz/protocols/common.h>

#define NV0_DATA_BITS   64
#define NV0_PAD_BITS    40 /* flat half-bits of padding, i.e. 20 phantom bits */
#define NV0_HALF_TOTAL  (NV0_PAD_BITS + NV0_DATA_BITS * 2)
#define NV0_HB_TE       500
#define NV0_GAP         5000
#define NV0_UPLOAD_CAP  (NV0_HALF_TOTAL + 2)

typedef struct SubGhzProtocolEncoderNissanV0 {
    SubGhzProtocolEncoderBase base;
    SubGhzProtocolBlockEncoder encoder;
    SubGhzBlockGeneric generic;
} SubGhzProtocolEncoderNissanV0;

void* subghz_protocol_encoder_nissan_v0_alloc(SubGhzEnvironment* environment) {
    UNUSED(environment);
    SubGhzProtocolEncoderNissanV0* instance = malloc(sizeof(SubGhzProtocolEncoderNissanV0));
    instance->base.protocol = &subghz_protocol_nissan_v0;
    instance->generic.protocol_name = instance->base.protocol->name;
    instance->encoder.upload = malloc(NV0_UPLOAD_CAP * sizeof(LevelDuration));
    instance->encoder.is_running = false;
    return instance;
}

void subghz_protocol_encoder_nissan_v0_free(void* context) {
    furi_assert(context);
    SubGhzProtocolEncoderNissanV0* instance = context;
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
    subghz_protocol_encoder_nissan_v0_deserialize(void* context, FlipperFormat* flipper_format) {
    { /* Valkyrie mismatch protection: reject a .sub whose Protocol != this encoder */
        FuriString* _ff_proto = furi_string_alloc();
        flipper_format_rewind(flipper_format);
        bool _ff_match = flipper_format_read_string(flipper_format, "Protocol", _ff_proto) &&
                         furi_string_equal(_ff_proto, ((SubGhzProtocolEncoderBase*)context)->protocol->name);
        furi_string_free(_ff_proto);
        if(!_ff_match) return SubGhzProtocolStatusError;
    }

    furi_assert(context);
    SubGhzProtocolEncoderNissanV0* instance = context;
    SubGhzProtocolStatus ret = SubGhzProtocolStatusError;

    do {
        flipper_format_rewind(flipper_format);
        ret = subghz_block_generic_deserialize(&instance->generic, flipper_format);
        if(ret != SubGhzProtocolStatusOk) break;

        if(instance->generic.data_count_bit != NV0_DATA_BITS) {
            ret = SubGhzProtocolStatusErrorParserBitCount;
            break;
        }

        uint64_t gdata = instance->generic.data;

        /* Build the flat half-bit sequence. */
        bool halves[NV0_HALF_TOTAL];
        int hi = 0;
        bool plevel = true;
        for(int i = 0; i < NV0_PAD_BITS; i++) {
            halves[hi++] = plevel;
            plevel = !plevel;
        }
        for(int i = 0; i < NV0_DATA_BITS; i++) {
            bool bit = ((gdata >> (63 - i)) & 1) != 0;
            halves[hi++] = !bit; /* a_i */
            halves[hi++] = bit; /* b_i */
        }

        /* Run-length encode into physical pulses. */
        size_t index = 0;
        int i = 0;
        while(i < NV0_HALF_TOTAL) {
            bool v = halves[i];
            int run = 1;
            while(i + run < NV0_HALF_TOTAL && halves[i + run] == v && run < 4) run++;
            instance->encoder.upload[index++] = level_duration_make(v, (uint32_t)(run * NV0_HB_TE - 25));
            i += run;
        }

        /* Trailing invalid-duration pulse: triggers process() immediately
         * without being absorbed as a half-bit. Alternates level from
         * the last real pulse to avoid a harness merge. */
        bool last_level = level_duration_get_level(instance->encoder.upload[index - 1]);
        instance->encoder.upload[index++] = level_duration_make(!last_level, NV0_GAP);

        instance->encoder.size_upload = index;
        instance->encoder.front = 0;
        instance->encoder.repeat = 3;
        instance->encoder.is_running = true;

        ret = SubGhzProtocolStatusOk;
    } while(false);

    return ret;
}

static const SubGhzProtocolEncoder enc_nissan_v0_vt = {
    .alloc = subghz_protocol_encoder_nissan_v0_alloc,
    .free = subghz_protocol_encoder_nissan_v0_free,
    .deserialize = subghz_protocol_encoder_nissan_v0_deserialize,
    .stop = subghz_protocol_encoder_common_stop,
    .yield = subghz_protocol_encoder_common_yield,
};

/* Plugin-local protocol object: encoder alloc points base.protocol here. */
const SubGhzProtocol subghz_protocol_nissan_v0 = {
    .name = NISSAN_V0_PROTOCOL_NAME,
    .type = SubGhzProtocolTypeDynamic,
    .flag = SubGhzProtocolFlag_433 | SubGhzProtocolFlag_315 | SubGhzProtocolFlag_AM |
            SubGhzProtocolFlag_Decodable | SubGhzProtocolFlag_Load | SubGhzProtocolFlag_Save |
            SubGhzProtocolFlag_Send,
    .decoder = NULL,
    .encoder = &enc_nissan_v0_vt,
};

static const SubGhzEncodePluginEntry enc_nissan_v0_entry = {.name = NISSAN_V0_PROTOCOL_NAME, .encoder = &enc_nissan_v0_vt};
static const FlipperAppPluginDescriptor enc_nissan_v0_descriptor = {.appid = SUBGHZ_ENCODE_PLUGIN_APP_ID, .ep_api_version = SUBGHZ_ENCODE_PLUGIN_API_VERSION, .entry_point = &enc_nissan_v0_entry};
const FlipperAppPluginDescriptor* enc_nissan_v0_ep(void) { return &enc_nissan_v0_descriptor; }
