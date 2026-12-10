/* enc_jeep_v0.fal : SD encoder for jeep_v0 (Valkyrie2.0 2026-12-03).
 *
 * Decode-only (32-bit hop encrypted upstream), so a verbatim replay of
 * the captured 96-bit frame is legitimate. Despite the "inverted
 * polarity" comment in jeep_v0.c, deriving jeep_v0_event()'s own level
 * mapping directly (short/long -> level?High:Low) and combining it with
 * the universal Manchester state-transition rule shows it needs the
 * EXACT SAME per-bit level choices as enc_honda_v6.c's proven algorithm
 * (Mid1,bit=0->(true,TL); Mid1,bit=1->(true,TS)(false,TS); Mid0,bit=1->
 * (false,TL); Mid0,bit=0->(false,TS)(true,TS)) -- so that inner loop is
 * reused verbatim.
 *
 * A second inversion applies on top: the firmware/decoder bit-inverts
 * the WHOLE accumulated 64-bit+32-bit value post-hoc ("data = ~data_lo"),
 * which is equivalent to inverting every bit individually -- so, like
 * enc_chevrolet_v0.c, this feeds !actual_bit as the per-bit target into
 * that reused state machine.
 *
 * Preamble: >=16 raw-duration short pulses (either level, duration-only
 * gate), then a priming LONG pulse that both exits the preamble and
 * advances Manchester state from Mid1 (its own decoded bit is discarded,
 * matching Audi V2's priming-pulse pattern) -- chosen here as level=true
 * (-> EventLongHigh from Mid1 -> bit discarded, state becomes Mid0), so
 * the main loop starts at man_mid1=false. Finalizes immediately at bit
 * 96. A trailing gap pulse is appended (same repeat-boundary-merge
 * lesson as enc_lexus_v0.c / enc_chevrolet_v0.c).
 */
#define subghz_protocol_encoder_common_stop enc_jeep_v0__subghz_protocol_encoder_common_stop
#define subghz_protocol_encoder_common_yield enc_jeep_v0__subghz_protocol_encoder_common_yield
#define subghz_protocol_encoder_jeep_v0_alloc enc_jeep_v0__subghz_protocol_encoder_jeep_v0_alloc
#define subghz_protocol_encoder_jeep_v0_deserialize enc_jeep_v0__subghz_protocol_encoder_jeep_v0_deserialize
#define subghz_protocol_encoder_jeep_v0_free enc_jeep_v0__subghz_protocol_encoder_jeep_v0_free
#define subghz_protocol_jeep_v0 enc_jeep_v0__subghz_protocol_jeep_v0
#include <lib/subghz/encode_plugin.h>
#include <flipper_application/flipper_application.h>
#include <string.h>
#include <lib/subghz/protocols/jeep_v0.h>
#include <lib/subghz/blocks/const.h>
#include <lib/subghz/blocks/decoder.h>
#include <lib/subghz/blocks/encoder.h>
#include <lib/subghz/blocks/generic.h>
#include <lib/subghz/blocks/math.h>
#include <lib/subghz/protocols/common.h>

#define JV0_TS       200
#define JV0_TL       400
#define JV0_PRE_N    16
#define JV0_GAP      3000
#define JV0_FRAME_BITS 96
#define JV0_UPLOAD_CAP (JV0_PRE_N + 1 + JV0_FRAME_BITS * 2 + 2)

typedef struct SubGhzProtocolEncoderJeepV0 {
    SubGhzProtocolEncoderBase base;
    SubGhzProtocolBlockEncoder encoder;
    SubGhzBlockGeneric generic;
} SubGhzProtocolEncoderJeepV0;

void* subghz_protocol_encoder_jeep_v0_alloc(SubGhzEnvironment* environment) {
    UNUSED(environment);
    SubGhzProtocolEncoderJeepV0* instance = malloc(sizeof(SubGhzProtocolEncoderJeepV0));
    instance->base.protocol = &subghz_protocol_jeep_v0;
    instance->generic.protocol_name = instance->base.protocol->name;
    instance->encoder.upload = malloc(JV0_UPLOAD_CAP * sizeof(LevelDuration));
    instance->encoder.is_running = false;
    return instance;
}

void subghz_protocol_encoder_jeep_v0_free(void* context) {
    furi_assert(context);
    SubGhzProtocolEncoderJeepV0* instance = context;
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
    subghz_protocol_encoder_jeep_v0_deserialize(void* context, FlipperFormat* flipper_format) {
    { /* Valkyrie mismatch protection: reject a .sub whose Protocol != this encoder */
        FuriString* _ff_proto = furi_string_alloc();
        flipper_format_rewind(flipper_format);
        bool _ff_match = flipper_format_read_string(flipper_format, "Protocol", _ff_proto) &&
                         furi_string_equal(_ff_proto, ((SubGhzProtocolEncoderBase*)context)->protocol->name);
        furi_string_free(_ff_proto);
        if(!_ff_match) return SubGhzProtocolStatusError;
    }

    furi_assert(context);
    SubGhzProtocolEncoderJeepV0* instance = context;
    SubGhzProtocolStatus ret = SubGhzProtocolStatusError;

    do {
        flipper_format_rewind(flipper_format);
        ret = subghz_block_generic_deserialize(&instance->generic, flipper_format);
        if(ret != SubGhzProtocolStatusOk) break;

        if(instance->generic.data_count_bit != JV0_FRAME_BITS) {
            ret = SubGhzProtocolStatusErrorParserBitCount;
            break;
        }

        uint32_t hop = 0;
        flipper_format_rewind(flipper_format);
        flipper_format_read_uint32(flipper_format, "Hop", &hop, 1);
        uint64_t gdata = instance->generic.data;

        size_t index = 0;

        /* Preamble: JV0_PRE_N short pulses, starting at level=true so the
         * 16th (even count) ends at false, alternating into the priming
         * long pulse below (level=true). */
        bool plevel = true;
        for(int i = 0; i < JV0_PRE_N; i++) {
            instance->encoder.upload[index++] = level_duration_make(plevel, JV0_TS);
            plevel = !plevel;
        }

        /* Priming pulse: level=true, long -> EventLongHigh from Mid1 ->
         * bit discarded, state becomes Mid0. */
        instance->encoder.upload[index++] = level_duration_make(true, JV0_TL);

        bool man_mid1 = false; /* state after priming */
        for(int i = 0; i < JV0_FRAME_BITS; i++) {
            bool actual_bit = (i < 64) ? (((gdata >> (63 - i)) & 1) != 0)
                                        : (((hop >> (31 - (i - 64))) & 1) != 0);
            bool v = !actual_bit; /* target raw manchester_advance() bit */

            /* Same level choices as enc_honda_v6.c's proven algorithm. */
            if(man_mid1) {
                if(!v) {
                    instance->encoder.upload[index++] = level_duration_make(true, JV0_TL);
                    man_mid1 = false;
                } else {
                    instance->encoder.upload[index++] = level_duration_make(true, JV0_TS);
                    instance->encoder.upload[index++] = level_duration_make(false, JV0_TS);
                    man_mid1 = true;
                }
            } else {
                if(v) {
                    instance->encoder.upload[index++] = level_duration_make(false, JV0_TL);
                    man_mid1 = true;
                } else {
                    instance->encoder.upload[index++] = level_duration_make(false, JV0_TS);
                    instance->encoder.upload[index++] = level_duration_make(true, JV0_TS);
                    man_mid1 = false;
                }
            }
        }

        /* Trailing gap: prevents a same-level merge at the repeat-cycle
         * boundary (see enc_lexus_v0.c). */
        bool last_level = level_duration_get_level(instance->encoder.upload[index - 1]);
        instance->encoder.upload[index++] = level_duration_make(!last_level, JV0_GAP);

        instance->encoder.size_upload = index;
        instance->encoder.front = 0;
        instance->encoder.repeat = 3;
        instance->encoder.is_running = true;

        ret = SubGhzProtocolStatusOk;
    } while(false);

    return ret;
}

static const SubGhzProtocolEncoder enc_jeep_v0_vt = {
    .alloc = subghz_protocol_encoder_jeep_v0_alloc,
    .free = subghz_protocol_encoder_jeep_v0_free,
    .deserialize = subghz_protocol_encoder_jeep_v0_deserialize,
    .stop = subghz_protocol_encoder_common_stop,
    .yield = subghz_protocol_encoder_common_yield,
};

/* Plugin-local protocol object: encoder alloc points base.protocol here. */
const SubGhzProtocol subghz_protocol_jeep_v0 = {
    .name = JEEP_V0_PROTOCOL_NAME,
    .type = SubGhzProtocolTypeDynamic,
    .flag = SubGhzProtocolFlag_433 | SubGhzProtocolFlag_315 | SubGhzProtocolFlag_AM |
            SubGhzProtocolFlag_Decodable | SubGhzProtocolFlag_Load | SubGhzProtocolFlag_Save |
            SubGhzProtocolFlag_Send,
    .decoder = NULL,
    .encoder = &enc_jeep_v0_vt,
};

static const SubGhzEncodePluginEntry enc_jeep_v0_entry = {.name = JEEP_V0_PROTOCOL_NAME, .encoder = &enc_jeep_v0_vt};
static const FlipperAppPluginDescriptor enc_jeep_v0_descriptor = {.appid = SUBGHZ_ENCODE_PLUGIN_APP_ID, .ep_api_version = SUBGHZ_ENCODE_PLUGIN_API_VERSION, .entry_point = &enc_jeep_v0_entry};
const FlipperAppPluginDescriptor* enc_jeep_v0_ep(void) { return &enc_jeep_v0_descriptor; }
