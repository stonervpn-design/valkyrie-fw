/* enc_lexus_v0.fal : SD encoder for lexus_v0 (Valkyrie2.0 2026-12-03).
 *
 * Decode-only (160-bit rolling code encrypted upstream), so a verbatim
 * replay of the captured 224-bit frame is legitimate. Frame layout:
 * [0..31] header (decoder discards it -- never extracted or checked, so
 * any value works) | [32..191] 160-bit rolling code (the "Rolling" hex
 * field) | [192..223] 32-bit serial ("Serial" field).
 *
 * Preamble: >=16 pulses in [250,470]us, THEN the first LONG pulse (while
 * still counting preamble) both transitions to Data AND is stored
 * directly as bit 0 (bit=level) -- a Mitsubishi-V1-style fall-through,
 * but here it is FORCED to be long (a short at this point restarts
 * instead of transitioning), so bit 0's pulse duration has no freedom --
 * only its level does, and that's exactly what bit=level needs. Bits
 * 1..223 use the standard "Ansatz C" half-bit engine (LONG=bit=level;
 * SHORT,SHORT=bit=2nd short's level) -- same family as Mitsubishi V1,
 * Renault V2, Mazda V1. A LONG arriving while half_bit is pending is a
 * decode ERROR here (like Renault V2), but since bit 0 is handled
 * separately and outside that general loop, no forced-bit0 special case
 * is needed inside the loop itself. Finalizes immediately at bit 224.
 *
 * Preamble is built so the pulse right after it (bit 0's LONG) alternates
 * correctly: with 16 preamble pulses (even count), starting the preamble
 * at level=bit0 makes the 16th preamble pulse end at level=!bit0, so the
 * following bit0 pulse (level=bit0) alternates cleanly.
 */
#define subghz_protocol_encoder_common_stop enc_lexus_v0__subghz_protocol_encoder_common_stop
#define subghz_protocol_encoder_common_yield enc_lexus_v0__subghz_protocol_encoder_common_yield
#define subghz_protocol_encoder_lexus_v0_alloc enc_lexus_v0__subghz_protocol_encoder_lexus_v0_alloc
#define subghz_protocol_encoder_lexus_v0_deserialize enc_lexus_v0__subghz_protocol_encoder_lexus_v0_deserialize
#define subghz_protocol_encoder_lexus_v0_free enc_lexus_v0__subghz_protocol_encoder_lexus_v0_free
#define subghz_protocol_lexus_v0 enc_lexus_v0__subghz_protocol_lexus_v0
#include <lib/subghz/encode_plugin.h>
#include <flipper_application/flipper_application.h>
#include <string.h>
#include <lib/subghz/protocols/lexus_v0.h>
#include <lib/subghz/blocks/const.h>
#include <lib/subghz/blocks/decoder.h>
#include <lib/subghz/blocks/encoder.h>
#include <lib/subghz/blocks/generic.h>
#include <lib/subghz/blocks/math.h>
#include <lib/subghz/protocols/common.h>

#define LV0_PRE_TE   350
#define LV0_TS       350
#define LV0_TL       700
#define LV0_PRE_N    16
#define LV0_HEADER_BITS 32
#define LV0_DATA_BITS   160
#define LV0_SERIAL_BITS 32
#define LV0_FRAME_BITS  224
#define LV0_DATA_BYTES  20
#define LV0_GAP         980
#define LV0_UPLOAD_CAP (LV0_PRE_N + LV0_FRAME_BITS * 2 + 4)

typedef struct SubGhzProtocolEncoderLexusV0 {
    SubGhzProtocolEncoderBase base;
    SubGhzProtocolBlockEncoder encoder;
    SubGhzBlockGeneric generic;
} SubGhzProtocolEncoderLexusV0;

void* subghz_protocol_encoder_lexus_v0_alloc(SubGhzEnvironment* environment) {
    UNUSED(environment);
    SubGhzProtocolEncoderLexusV0* instance = malloc(sizeof(SubGhzProtocolEncoderLexusV0));
    instance->base.protocol = &subghz_protocol_lexus_v0;
    instance->generic.protocol_name = instance->base.protocol->name;
    instance->encoder.upload = malloc(LV0_UPLOAD_CAP * sizeof(LevelDuration));
    instance->encoder.is_running = false;
    return instance;
}

void subghz_protocol_encoder_lexus_v0_free(void* context) {
    furi_assert(context);
    SubGhzProtocolEncoderLexusV0* instance = context;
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
    subghz_protocol_encoder_lexus_v0_deserialize(void* context, FlipperFormat* flipper_format) {
    { /* Valkyrie mismatch protection: reject a .sub whose Protocol != this encoder */
        FuriString* _ff_proto = furi_string_alloc();
        flipper_format_rewind(flipper_format);
        bool _ff_match = flipper_format_read_string(flipper_format, "Protocol", _ff_proto) &&
                         furi_string_equal(_ff_proto, ((SubGhzProtocolEncoderBase*)context)->protocol->name);
        furi_string_free(_ff_proto);
        if(!_ff_match) return SubGhzProtocolStatusError;
    }

    furi_assert(context);
    SubGhzProtocolEncoderLexusV0* instance = context;
    SubGhzProtocolStatus ret = SubGhzProtocolStatusError;

    do {
        flipper_format_rewind(flipper_format);
        ret = subghz_block_generic_deserialize(&instance->generic, flipper_format);
        if(ret != SubGhzProtocolStatusOk) break;

        if(instance->generic.data_count_bit != LV0_FRAME_BITS) {
            ret = SubGhzProtocolStatusErrorParserBitCount;
            break;
        }

        uint8_t rolling[LV0_DATA_BYTES] = {0};
        flipper_format_rewind(flipper_format);
        bool have_rolling = flipper_format_read_hex(flipper_format, "Rolling", rolling, LV0_DATA_BYTES);

        uint32_t serial = 0;
        flipper_format_rewind(flipper_format);
        flipper_format_read_uint32(flipper_format, "Serial", &serial, 1);
        if(!have_rolling) {
            /* fall back to generic.data for the first 8 bytes only */
            uint64_t gdata = instance->generic.data;
            for(int k = 0; k < 8; k++) rolling[k] = (uint8_t)(gdata >> (56 - 8 * k));
        }

        size_t index = 0;

        bool bit0 = false; /* header is discarded by the decoder; any value works */

        /* Preamble: LV0_PRE_N pulses in-range, starting at level=bit0 so the
         * 16th (even count) ends at !bit0, alternating cleanly into bit0's
         * own LONG pulse below. */
        bool plevel = bit0;
        for(int i = 0; i < LV0_PRE_N; i++) {
            instance->encoder.upload[index++] = level_duration_make(plevel, LV0_PRE_TE);
            plevel = !plevel;
        }

        /* Bit 0 (header bit 0): forced LONG, bit=level=bit0. */
        instance->encoder.upload[index++] = level_duration_make(bit0, LV0_TL);
        bool cur_level = !bit0;

        for(int i = 1; i < LV0_FRAME_BITS; i++) {
            bool v;
            if(i < LV0_HEADER_BITS) {
                v = false; /* header, discarded by decoder */
            } else if(i < LV0_HEADER_BITS + LV0_DATA_BITS) {
                int bi = i - LV0_HEADER_BITS;
                v = ((rolling[bi >> 3] >> (7 - (bi & 7))) & 1) != 0;
            } else {
                int bi = i - LV0_HEADER_BITS - LV0_DATA_BITS;
                v = ((serial >> (31 - bi)) & 1) != 0;
            }

            if(cur_level == v) {
                instance->encoder.upload[index++] = level_duration_make(cur_level, LV0_TL);
                cur_level = !cur_level;
            } else {
                instance->encoder.upload[index++] = level_duration_make(cur_level, LV0_TS);
                cur_level = !cur_level;
                instance->encoder.upload[index++] = level_duration_make(cur_level, LV0_TS);
                cur_level = !cur_level;
            }
        }

        /* Trailing gap: without this, encoder.repeat's loop-back joins this
         * cycle's last pulse directly to the next cycle's first pulse with
         * no separation; if they land on the same level, the harness's
         * adjacent-same-level merge corrupts the boundary (silently
         * extends the last bit's pulse into the next cycle's preamble,
         * breaking Manchester sync). A real gap pulse (>=LV0_GAP) prevents
         * the merge and is itself ignored harmlessly by Reset. */
        instance->encoder.upload[index++] = level_duration_make(cur_level, LV0_GAP + 1000);

        instance->encoder.size_upload = index;
        instance->encoder.front = 0;
        instance->encoder.repeat = 3;
        instance->encoder.is_running = true;

        ret = SubGhzProtocolStatusOk;
    } while(false);

    return ret;
}

static const SubGhzProtocolEncoder enc_lexus_v0_vt = {
    .alloc = subghz_protocol_encoder_lexus_v0_alloc,
    .free = subghz_protocol_encoder_lexus_v0_free,
    .deserialize = subghz_protocol_encoder_lexus_v0_deserialize,
    .stop = subghz_protocol_encoder_common_stop,
    .yield = subghz_protocol_encoder_common_yield,
};

/* Plugin-local protocol object: encoder alloc points base.protocol here. */
const SubGhzProtocol subghz_protocol_lexus_v0 = {
    .name = LEXUS_V0_PROTOCOL_NAME,
    .type = SubGhzProtocolTypeDynamic,
    .flag = SubGhzProtocolFlag_433 | SubGhzProtocolFlag_315 | SubGhzProtocolFlag_AM |
            SubGhzProtocolFlag_FM | SubGhzProtocolFlag_Decodable | SubGhzProtocolFlag_Load |
            SubGhzProtocolFlag_Save | SubGhzProtocolFlag_Send,
    .decoder = NULL,
    .encoder = &enc_lexus_v0_vt,
};

static const SubGhzEncodePluginEntry enc_lexus_v0_entry = {.name = LEXUS_V0_PROTOCOL_NAME, .encoder = &enc_lexus_v0_vt};
static const FlipperAppPluginDescriptor enc_lexus_v0_descriptor = {.appid = SUBGHZ_ENCODE_PLUGIN_APP_ID, .ep_api_version = SUBGHZ_ENCODE_PLUGIN_API_VERSION, .entry_point = &enc_lexus_v0_entry};
const FlipperAppPluginDescriptor* enc_lexus_v0_ep(void) { return &enc_lexus_v0_descriptor; }
