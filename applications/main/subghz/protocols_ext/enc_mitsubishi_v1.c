/* enc_mitsubishi_v1.fal : SD encoder for mitsubishi_v1 (Valkyrie2.0 2026-12-03).
 *
 * Decode-only (42-bit hop encrypted upstream), so a verbatim replay of the
 * captured 96-bit frame is legitimate. The 32-bit sync (0x1E4C11A7) is
 * already the top 32 bits of generic.data -- part of the frame, not a
 * separate preamble -- so nothing extra needs to be manufactured.
 *
 * Bit engine ("Ansatz C", same as Mazda V1/Renault V2, already verified):
 * a LONG pulse emits one bit equal to its own level; a SHORT,SHORT pair
 * emits one bit equal to the SECOND short's level. Unlike Renault V2,
 * there is no forced kickoff here: Reset->Collect falls through to
 * process the very first pulse directly (half starts false), so bit 0
 * can freely use either representation with no special-casing. Finalizes
 * on any unrecognized/gap duration.
 *
 * generic.data holds frame bits 0..63 (sync+fix+btn+cnt+hop[9:0]); the
 * remaining frame bits 64..95 are exactly HopLo (hop's low 32 bits).
 */
#define subghz_protocol_encoder_common_stop enc_mitsubishi_v1__subghz_protocol_encoder_common_stop
#define subghz_protocol_encoder_common_yield enc_mitsubishi_v1__subghz_protocol_encoder_common_yield
#define subghz_protocol_encoder_mitsubishi_v1_alloc enc_mitsubishi_v1__subghz_protocol_encoder_mitsubishi_v1_alloc
#define subghz_protocol_encoder_mitsubishi_v1_deserialize enc_mitsubishi_v1__subghz_protocol_encoder_mitsubishi_v1_deserialize
#define subghz_protocol_encoder_mitsubishi_v1_free enc_mitsubishi_v1__subghz_protocol_encoder_mitsubishi_v1_free
#define subghz_protocol_mitsubishi_v1 enc_mitsubishi_v1__subghz_protocol_mitsubishi_v1
#include <lib/subghz/encode_plugin.h>
#include <flipper_application/flipper_application.h>
#include <string.h>
#include <lib/subghz/protocols/mitsubishi_v1.h>
#include <lib/subghz/blocks/const.h>
#include <lib/subghz/blocks/decoder.h>
#include <lib/subghz/blocks/encoder.h>
#include <lib/subghz/blocks/generic.h>
#include <lib/subghz/blocks/math.h>
#include <lib/subghz/protocols/common.h>

#define MV1_TS      200
#define MV1_TL      400
#define MV1_BITS    96
#define MV1_GAP     5000
#define MV1_UPLOAD_CAP (MV1_BITS * 2 + 1)

typedef struct SubGhzProtocolEncoderMitsubishiV1 {
    SubGhzProtocolEncoderBase base;
    SubGhzProtocolBlockEncoder encoder;
    SubGhzBlockGeneric generic;
} SubGhzProtocolEncoderMitsubishiV1;

void* subghz_protocol_encoder_mitsubishi_v1_alloc(SubGhzEnvironment* environment) {
    UNUSED(environment);
    SubGhzProtocolEncoderMitsubishiV1* instance = malloc(sizeof(SubGhzProtocolEncoderMitsubishiV1));
    instance->base.protocol = &subghz_protocol_mitsubishi_v1;
    instance->generic.protocol_name = instance->base.protocol->name;
    instance->encoder.upload = malloc(MV1_UPLOAD_CAP * sizeof(LevelDuration));
    instance->encoder.is_running = false;
    return instance;
}

void subghz_protocol_encoder_mitsubishi_v1_free(void* context) {
    furi_assert(context);
    SubGhzProtocolEncoderMitsubishiV1* instance = context;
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
    subghz_protocol_encoder_mitsubishi_v1_deserialize(void* context, FlipperFormat* flipper_format) {
    { /* Valkyrie mismatch protection: reject a .sub whose Protocol != this encoder */
        FuriString* _ff_proto = furi_string_alloc();
        flipper_format_rewind(flipper_format);
        bool _ff_match = flipper_format_read_string(flipper_format, "Protocol", _ff_proto) &&
                         furi_string_equal(_ff_proto, ((SubGhzProtocolEncoderBase*)context)->protocol->name);
        furi_string_free(_ff_proto);
        if(!_ff_match) return SubGhzProtocolStatusError;
    }

    furi_assert(context);
    SubGhzProtocolEncoderMitsubishiV1* instance = context;
    SubGhzProtocolStatus ret = SubGhzProtocolStatusError;

    do {
        flipper_format_rewind(flipper_format);
        ret = subghz_block_generic_deserialize(&instance->generic, flipper_format);
        if(ret != SubGhzProtocolStatusOk) break;

        if(instance->generic.data_count_bit != MV1_BITS) {
            ret = SubGhzProtocolStatusErrorParserBitCount;
            break;
        }

        uint32_t hop_lo = 0;
        flipper_format_rewind(flipper_format);
        flipper_format_read_uint32(flipper_format, "HopLo", &hop_lo, 1);
        uint64_t gdata = instance->generic.data;

        size_t index = 0;
        bool cur_level = true; /* arbitrary starting choice; no forced kickoff here */

        for(int i = 0; i < MV1_BITS; i++) {
            bool v = (i < 64) ? (((gdata >> (63 - i)) & 1) != 0)
                               : (((hop_lo >> (95 - i)) & 1) != 0);
            if(cur_level == v) {
                instance->encoder.upload[index++] = level_duration_make(cur_level, MV1_TL);
                cur_level = !cur_level;
            } else {
                instance->encoder.upload[index++] = level_duration_make(cur_level, MV1_TS);
                cur_level = !cur_level;
                instance->encoder.upload[index++] = level_duration_make(cur_level, MV1_TS);
                cur_level = !cur_level;
            }
        }

        instance->encoder.upload[index++] = level_duration_make(cur_level, MV1_GAP);

        instance->encoder.size_upload = index;
        instance->encoder.front = 0;
        instance->encoder.repeat = 3;
        instance->encoder.is_running = true;

        ret = SubGhzProtocolStatusOk;
    } while(false);

    return ret;
}

static const SubGhzProtocolEncoder enc_mitsubishi_v1_vt = {
    .alloc = subghz_protocol_encoder_mitsubishi_v1_alloc,
    .free = subghz_protocol_encoder_mitsubishi_v1_free,
    .deserialize = subghz_protocol_encoder_mitsubishi_v1_deserialize,
    .stop = subghz_protocol_encoder_common_stop,
    .yield = subghz_protocol_encoder_common_yield,
};

/* Plugin-local protocol object: encoder alloc points base.protocol here. */
const SubGhzProtocol subghz_protocol_mitsubishi_v1 = {
    .name = MITSUBISHI_V1_PROTOCOL_NAME,
    .type = SubGhzProtocolTypeDynamic,
    .flag = SubGhzProtocolFlag_433 | SubGhzProtocolFlag_315 | SubGhzProtocolFlag_FM |
            SubGhzProtocolFlag_Decodable | SubGhzProtocolFlag_Load | SubGhzProtocolFlag_Save |
            SubGhzProtocolFlag_Send,
    .decoder = NULL,
    .encoder = &enc_mitsubishi_v1_vt,
};

static const SubGhzEncodePluginEntry enc_mitsubishi_v1_entry = {.name = MITSUBISHI_V1_PROTOCOL_NAME, .encoder = &enc_mitsubishi_v1_vt};
static const FlipperAppPluginDescriptor enc_mitsubishi_v1_descriptor = {.appid = SUBGHZ_ENCODE_PLUGIN_APP_ID, .ep_api_version = SUBGHZ_ENCODE_PLUGIN_API_VERSION, .entry_point = &enc_mitsubishi_v1_entry};
const FlipperAppPluginDescriptor* enc_mitsubishi_v1_ep(void) { return &enc_mitsubishi_v1_descriptor; }
