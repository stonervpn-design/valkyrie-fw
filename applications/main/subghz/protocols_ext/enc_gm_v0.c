/* enc_gm_v0.fal : SD encoder for gm_v0 (Valkyrie2.0 2026-12-03).
 *
 * Decode-only (rolling tail encrypted upstream), so a verbatim replay of
 * the captured 96-bit frame is legitimate. The decoder's serial-
 * confirmation gate (needs the SAME serial on 2 separate frames before
 * emitting) is satisfied naturally by the normal repeat=3 upload cycling.
 *
 * Structurally identical to enc_jeep_v0.c (same priming-long-pulse
 * preamble exit, same Mid1/Mid0 Manchester level convention: level=true
 * -> ShortHigh/LongHigh), confirmed from gm_v0's own event mapping --
 * EXCEPT there is no final bit-inversion here (bit = data_bit directly,
 * no "~"), so each target level is simply !bit as usual with no extra
 * flip. generic.data holds the top 64 bits (incl. the 31-bit serial);
 * "Cnt" holds the remaining 32-bit tail.
 *
 * Preamble: >=24 raw-duration short pulses (either level, duration-only
 * gate), then a priming LONG pulse (level=true chosen here -> EventLongHigh
 * from Mid1 -> bit discarded, state becomes Mid0). Finalizes immediately
 * at bit 96. A trailing gap pulse avoids a same-level merge at the
 * repeat-cycle boundary (see enc_lexus_v0.c).
 */
#define subghz_protocol_encoder_common_stop enc_gm_v0__subghz_protocol_encoder_common_stop
#define subghz_protocol_encoder_common_yield enc_gm_v0__subghz_protocol_encoder_common_yield
#define subghz_protocol_encoder_gm_v0_alloc enc_gm_v0__subghz_protocol_encoder_gm_v0_alloc
#define subghz_protocol_encoder_gm_v0_deserialize enc_gm_v0__subghz_protocol_encoder_gm_v0_deserialize
#define subghz_protocol_encoder_gm_v0_free enc_gm_v0__subghz_protocol_encoder_gm_v0_free
#define subghz_protocol_gm_v0 enc_gm_v0__subghz_protocol_gm_v0
#include <lib/subghz/encode_plugin.h>
#include <flipper_application/flipper_application.h>
#include <string.h>
#include <lib/subghz/protocols/gm_v0.h>
#include <lib/subghz/blocks/const.h>
#include <lib/subghz/blocks/decoder.h>
#include <lib/subghz/blocks/encoder.h>
#include <lib/subghz/blocks/generic.h>
#include <lib/subghz/blocks/math.h>
#include <lib/subghz/protocols/common.h>

#define GV0_TS       120
#define GV0_TL       240
#define GV0_PRE_N    24
#define GV0_GAP      3000
#define GV0_FRAME_BITS 96
#define GV0_UPLOAD_CAP (GV0_PRE_N + 1 + GV0_FRAME_BITS * 2 + 2)

typedef struct SubGhzProtocolEncoderGmV0 {
    SubGhzProtocolEncoderBase base;
    SubGhzProtocolBlockEncoder encoder;
    SubGhzBlockGeneric generic;
} SubGhzProtocolEncoderGmV0;

void* subghz_protocol_encoder_gm_v0_alloc(SubGhzEnvironment* environment) {
    UNUSED(environment);
    SubGhzProtocolEncoderGmV0* instance = malloc(sizeof(SubGhzProtocolEncoderGmV0));
    instance->base.protocol = &subghz_protocol_gm_v0;
    instance->generic.protocol_name = instance->base.protocol->name;
    instance->encoder.upload = malloc(GV0_UPLOAD_CAP * sizeof(LevelDuration));
    instance->encoder.is_running = false;
    return instance;
}

void subghz_protocol_encoder_gm_v0_free(void* context) {
    furi_assert(context);
    SubGhzProtocolEncoderGmV0* instance = context;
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
    subghz_protocol_encoder_gm_v0_deserialize(void* context, FlipperFormat* flipper_format) {
    { /* Valkyrie mismatch protection: reject a .sub whose Protocol != this encoder */
        FuriString* _ff_proto = furi_string_alloc();
        flipper_format_rewind(flipper_format);
        bool _ff_match = flipper_format_read_string(flipper_format, "Protocol", _ff_proto) &&
                         furi_string_equal(_ff_proto, ((SubGhzProtocolEncoderBase*)context)->protocol->name);
        furi_string_free(_ff_proto);
        if(!_ff_match) return SubGhzProtocolStatusError;
    }

    furi_assert(context);
    SubGhzProtocolEncoderGmV0* instance = context;
    SubGhzProtocolStatus ret = SubGhzProtocolStatusError;

    do {
        flipper_format_rewind(flipper_format);
        ret = subghz_block_generic_deserialize(&instance->generic, flipper_format);
        if(ret != SubGhzProtocolStatusOk) break;

        if(instance->generic.data_count_bit != GV0_FRAME_BITS) {
            ret = SubGhzProtocolStatusErrorParserBitCount;
            break;
        }

        uint32_t cnt = 0;
        flipper_format_rewind(flipper_format);
        flipper_format_read_uint32(flipper_format, "Cnt", &cnt, 1);
        uint64_t gdata = instance->generic.data;

        size_t index = 0;

        /* Preamble: GV0_PRE_N short pulses, starting at level=true so the
         * 24th (even count) ends at false, alternating into the priming
         * long pulse below (level=true). */
        bool plevel = true;
        for(int i = 0; i < GV0_PRE_N; i++) {
            instance->encoder.upload[index++] = level_duration_make(plevel, GV0_TS);
            plevel = !plevel;
        }

        /* Priming pulse: level=true, long -> EventLongHigh from Mid1 ->
         * bit discarded, state becomes Mid0. */
        instance->encoder.upload[index++] = level_duration_make(true, GV0_TL);

        bool man_mid1 = false; /* state after priming */
        for(int i = 0; i < GV0_FRAME_BITS; i++) {
            bool bit = (i < 64) ? (((gdata >> (63 - i)) & 1) != 0)
                                 : (((cnt >> (31 - (i - 64))) & 1) != 0);

            /* Same level choices as enc_honda_v6.c / enc_jeep_v0.c. */
            if(man_mid1) {
                if(!bit) {
                    instance->encoder.upload[index++] = level_duration_make(true, GV0_TL);
                    man_mid1 = false;
                } else {
                    instance->encoder.upload[index++] = level_duration_make(true, GV0_TS);
                    instance->encoder.upload[index++] = level_duration_make(false, GV0_TS);
                    man_mid1 = true;
                }
            } else {
                if(bit) {
                    instance->encoder.upload[index++] = level_duration_make(false, GV0_TL);
                    man_mid1 = true;
                } else {
                    instance->encoder.upload[index++] = level_duration_make(false, GV0_TS);
                    instance->encoder.upload[index++] = level_duration_make(true, GV0_TS);
                    man_mid1 = false;
                }
            }
        }

        /* Trailing gap: prevents a same-level merge at the repeat-cycle
         * boundary (see enc_lexus_v0.c). */
        bool last_level = level_duration_get_level(instance->encoder.upload[index - 1]);
        instance->encoder.upload[index++] = level_duration_make(!last_level, GV0_GAP);

        instance->encoder.size_upload = index;
        instance->encoder.front = 0;
        instance->encoder.repeat = 3;
        instance->encoder.is_running = true;

        ret = SubGhzProtocolStatusOk;
    } while(false);

    return ret;
}

static const SubGhzProtocolEncoder enc_gm_v0_vt = {
    .alloc = subghz_protocol_encoder_gm_v0_alloc,
    .free = subghz_protocol_encoder_gm_v0_free,
    .deserialize = subghz_protocol_encoder_gm_v0_deserialize,
    .stop = subghz_protocol_encoder_common_stop,
    .yield = subghz_protocol_encoder_common_yield,
};

/* Plugin-local protocol object: encoder alloc points base.protocol here. */
const SubGhzProtocol subghz_protocol_gm_v0 = {
    .name = GM_V0_PROTOCOL_NAME,
    .type = SubGhzProtocolTypeDynamic,
    .flag = SubGhzProtocolFlag_433 | SubGhzProtocolFlag_315 | SubGhzProtocolFlag_AM |
            SubGhzProtocolFlag_Decodable | SubGhzProtocolFlag_Load | SubGhzProtocolFlag_Save |
            SubGhzProtocolFlag_Send,
    .decoder = NULL,
    .encoder = &enc_gm_v0_vt,
};

static const SubGhzEncodePluginEntry enc_gm_v0_entry = {.name = GM_V0_PROTOCOL_NAME, .encoder = &enc_gm_v0_vt};
static const FlipperAppPluginDescriptor enc_gm_v0_descriptor = {.appid = SUBGHZ_ENCODE_PLUGIN_APP_ID, .ep_api_version = SUBGHZ_ENCODE_PLUGIN_API_VERSION, .entry_point = &enc_gm_v0_entry};
const FlipperAppPluginDescriptor* enc_gm_v0_ep(void) { return &enc_gm_v0_descriptor; }
