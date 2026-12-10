/* enc_bmw_v2.fal : SD encoder for bmw_v2 (Valkyrie2.0 2026-12-03).
 *
 * Decode-only (40-bit rolling code encrypted upstream), so a verbatim
 * replay of generic.data (the full 56-bit frame: header(8)=0xCF |
 * rolling(40) | trailer(8)=0x3A) is legitimate.
 *
 * Same CLEAR/PENDING "te_last half-period accumulator" state machine as
 * enc_bmw_v3.c (bit = INVERSE of the completing pulse's level; a LONG
 * pulse while PENDING stays PENDING instead of clearing -- the edge case
 * that stalled an earlier attempt here, now solved the same way as BMW
 * V3: since the decoded bit depends ONLY on level, never on which path
 * produced it, every bit is represented by whichever construction keeps
 * physical level alternation intact: a single LONG when it already
 * differs from the previous pulse's level, or a free-level SHORT "setup"
 * pulse (breaks the merge) followed by the forced-level SHORT
 * "completion" pulse when it would otherwise repeat.
 *
 * Unlike BMW V3, there is no header SEARCH here: the decoder just counts
 * bits (no running sliding-window check mid-stream) and calls
 * bmw_v2_try_emit() either once >64 bits have been collected, OR as soon
 * as an invalid-duration pulse arrives -- both paths right-align to the
 * last 56 bits before checking the header/trailer. Transmitting EXACTLY
 * 56 bits (no slack) and then a trailing invalid-duration pulse triggers
 * emit with a clean 1:1 alignment, no right-shift needed. Kickoff:
 * WaitGap->Manchester requires level=true (any short/long duration),
 * landing PENDING with no bit emitted -- bit 0 (the header's MSB, always
 * 1 since header==0xCF) only needs its own completion pulse, and its
 * required level (false) is guaranteed to alternate from the kickoff's
 * forced true.
 */
#define subghz_protocol_encoder_common_stop enc_bmw_v2__subghz_protocol_encoder_common_stop
#define subghz_protocol_encoder_common_yield enc_bmw_v2__subghz_protocol_encoder_common_yield
#define subghz_protocol_encoder_bmw_v2_alloc enc_bmw_v2__subghz_protocol_encoder_bmw_v2_alloc
#define subghz_protocol_encoder_bmw_v2_deserialize enc_bmw_v2__subghz_protocol_encoder_bmw_v2_deserialize
#define subghz_protocol_encoder_bmw_v2_free enc_bmw_v2__subghz_protocol_encoder_bmw_v2_free
#define subghz_protocol_bmw_v2 enc_bmw_v2__subghz_protocol_bmw_v2
#include <lib/subghz/encode_plugin.h>
#include <flipper_application/flipper_application.h>
#include <string.h>
#include <lib/subghz/protocols/bmw_v2.h>
#include <lib/subghz/blocks/const.h>
#include <lib/subghz/blocks/decoder.h>
#include <lib/subghz/blocks/encoder.h>
#include <lib/subghz/blocks/generic.h>
#include <lib/subghz/blocks/math.h>
#include <lib/subghz/protocols/common.h>

#define BV2_TS      500
#define BV2_TL      1000
#define BV2_GAP     2500
#define BV2_FRAME_BITS 56
#define BV2_UPLOAD_CAP (2 + BV2_FRAME_BITS * 2 + 2)

typedef struct SubGhzProtocolEncoderBmwV2 {
    SubGhzProtocolEncoderBase base;
    SubGhzProtocolBlockEncoder encoder;
    SubGhzBlockGeneric generic;
} SubGhzProtocolEncoderBmwV2;

void* subghz_protocol_encoder_bmw_v2_alloc(SubGhzEnvironment* environment) {
    UNUSED(environment);
    SubGhzProtocolEncoderBmwV2* instance = malloc(sizeof(SubGhzProtocolEncoderBmwV2));
    instance->base.protocol = &subghz_protocol_bmw_v2;
    instance->generic.protocol_name = instance->base.protocol->name;
    instance->encoder.upload = malloc(BV2_UPLOAD_CAP * sizeof(LevelDuration));
    instance->encoder.is_running = false;
    return instance;
}

void subghz_protocol_encoder_bmw_v2_free(void* context) {
    furi_assert(context);
    SubGhzProtocolEncoderBmwV2* instance = context;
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
    subghz_protocol_encoder_bmw_v2_deserialize(void* context, FlipperFormat* flipper_format) {
    { /* Valkyrie mismatch protection: reject a .sub whose Protocol != this encoder */
        FuriString* _ff_proto = furi_string_alloc();
        flipper_format_rewind(flipper_format);
        bool _ff_match = flipper_format_read_string(flipper_format, "Protocol", _ff_proto) &&
                         furi_string_equal(_ff_proto, ((SubGhzProtocolEncoderBase*)context)->protocol->name);
        furi_string_free(_ff_proto);
        if(!_ff_match) return SubGhzProtocolStatusError;
    }

    furi_assert(context);
    SubGhzProtocolEncoderBmwV2* instance = context;
    SubGhzProtocolStatus ret = SubGhzProtocolStatusError;

    do {
        flipper_format_rewind(flipper_format);
        ret = subghz_block_generic_deserialize(&instance->generic, flipper_format);
        if(ret != SubGhzProtocolStatusOk) break;

        if(instance->generic.data_count_bit != BV2_FRAME_BITS) {
            ret = SubGhzProtocolStatusErrorParserBitCount;
            break;
        }

        uint64_t gdata = instance->generic.data;

        size_t index = 0;

        /* Kickoff: level=true, short duration, forced. */
        instance->encoder.upload[index++] = level_duration_make(true, BV2_TS);

        /* bit 0 (header MSB, always 1 since header==0xCF) completes the
         * kickoff's pending short. required_level = !bit = false. */
        bool cur_level = false;
        instance->encoder.upload[index++] = level_duration_make(cur_level, BV2_TS);

        for(int i = 1; i < BV2_FRAME_BITS; i++) {
            bool bit = ((gdata >> (55 - i)) & 1) != 0;
            bool target_level = !bit;

            if(cur_level != target_level) {
                instance->encoder.upload[index++] = level_duration_make(target_level, BV2_TL);
                cur_level = target_level;
            } else {
                bool setup_level = !target_level;
                instance->encoder.upload[index++] = level_duration_make(setup_level, BV2_TS);
                instance->encoder.upload[index++] = level_duration_make(target_level, BV2_TS);
                cur_level = target_level;
            }
        }

        /* Trailing invalid-duration pulse: triggers try_emit() immediately
         * with a clean 56-bit alignment (no right-shift), and also
         * prevents a same-level merge at the repeat-cycle boundary (see
         * enc_lexus_v0.c). */
        instance->encoder.upload[index++] = level_duration_make(!cur_level, BV2_GAP);

        instance->encoder.size_upload = index;
        instance->encoder.front = 0;
        instance->encoder.repeat = 3;
        instance->encoder.is_running = true;

        ret = SubGhzProtocolStatusOk;
    } while(false);

    return ret;
}

static const SubGhzProtocolEncoder enc_bmw_v2_vt = {
    .alloc = subghz_protocol_encoder_bmw_v2_alloc,
    .free = subghz_protocol_encoder_bmw_v2_free,
    .deserialize = subghz_protocol_encoder_bmw_v2_deserialize,
    .stop = subghz_protocol_encoder_common_stop,
    .yield = subghz_protocol_encoder_common_yield,
};

/* Plugin-local protocol object: encoder alloc points base.protocol here. */
const SubGhzProtocol subghz_protocol_bmw_v2 = {
    .name = BMW_V2_PROTOCOL_NAME,
    .type = SubGhzProtocolTypeDynamic,
    .flag = SubGhzProtocolFlag_433 | SubGhzProtocolFlag_315 | SubGhzProtocolFlag_AM |
            SubGhzProtocolFlag_Decodable | SubGhzProtocolFlag_Load | SubGhzProtocolFlag_Save |
            SubGhzProtocolFlag_Send,
    .decoder = NULL,
    .encoder = &enc_bmw_v2_vt,
};

static const SubGhzEncodePluginEntry enc_bmw_v2_entry = {.name = BMW_V2_PROTOCOL_NAME, .encoder = &enc_bmw_v2_vt};
static const FlipperAppPluginDescriptor enc_bmw_v2_descriptor = {.appid = SUBGHZ_ENCODE_PLUGIN_APP_ID, .ep_api_version = SUBGHZ_ENCODE_PLUGIN_API_VERSION, .entry_point = &enc_bmw_v2_entry};
const FlipperAppPluginDescriptor* enc_bmw_v2_ep(void) { return &enc_bmw_v2_descriptor; }
