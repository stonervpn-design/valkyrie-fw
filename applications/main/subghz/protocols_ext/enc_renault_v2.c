/* enc_renault_v2.fal : SD encoder for renault_v2 (Valkyrie2.0 2026-12-03).
 *
 * Decode-only (the entire 82-bit payload is encrypted, identify-only), so
 * a verbatim replay of the captured frame is legitimate. The 16-bit sync
 * word (0x71EA) is already the top 16 bits of generic.data -- not a
 * separate preamble -- so no sync needs to be manufactured, just the raw
 * 82 bits (64 from generic.data + 18 from the "Data2" tail field).
 *
 * Bit engine ("Ansatz C", same scheme as Mazda V1, already verified): a
 * LONG pulse emits one bit equal to its own level directly; a SHORT,SHORT
 * pair emits one bit equal to the SECOND short's level. The kickoff (any
 * level, just needs to be short) consumes the first half of bit 0 without
 * emitting, exactly like Mazda V1's reset step. Finalizes on any
 * unrecognized-duration pulse.
 */
#define subghz_protocol_encoder_common_stop enc_renault_v2__subghz_protocol_encoder_common_stop
#define subghz_protocol_encoder_common_yield enc_renault_v2__subghz_protocol_encoder_common_yield
#define subghz_protocol_encoder_renault_v2_alloc enc_renault_v2__subghz_protocol_encoder_renault_v2_alloc
#define subghz_protocol_encoder_renault_v2_deserialize enc_renault_v2__subghz_protocol_encoder_renault_v2_deserialize
#define subghz_protocol_encoder_renault_v2_free enc_renault_v2__subghz_protocol_encoder_renault_v2_free
#define subghz_protocol_renault_v2 enc_renault_v2__subghz_protocol_renault_v2
#include <lib/subghz/encode_plugin.h>
#include <flipper_application/flipper_application.h>
#include <string.h>
#include <lib/subghz/protocols/renault_v2.h>
#include <lib/subghz/blocks/const.h>
#include <lib/subghz/blocks/decoder.h>
#include <lib/subghz/blocks/encoder.h>
#include <lib/subghz/blocks/generic.h>
#include <lib/subghz/blocks/math.h>
#include <lib/subghz/protocols/common.h>

#define RV2_TS      230
#define RV2_TL      460
#define RV2_BITS    82
#define RV2_GAP     5000
#define RV2_UPLOAD_CAP (1 + RV2_BITS * 2 + 1)

typedef struct SubGhzProtocolEncoderRenaultV2 {
    SubGhzProtocolEncoderBase base;
    SubGhzProtocolBlockEncoder encoder;
    SubGhzBlockGeneric generic;
} SubGhzProtocolEncoderRenaultV2;

void* subghz_protocol_encoder_renault_v2_alloc(SubGhzEnvironment* environment) {
    UNUSED(environment);
    SubGhzProtocolEncoderRenaultV2* instance = malloc(sizeof(SubGhzProtocolEncoderRenaultV2));
    instance->base.protocol = &subghz_protocol_renault_v2;
    instance->generic.protocol_name = instance->base.protocol->name;
    instance->encoder.upload = malloc(RV2_UPLOAD_CAP * sizeof(LevelDuration));
    instance->encoder.is_running = false;
    return instance;
}

void subghz_protocol_encoder_renault_v2_free(void* context) {
    furi_assert(context);
    SubGhzProtocolEncoderRenaultV2* instance = context;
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
    subghz_protocol_encoder_renault_v2_deserialize(void* context, FlipperFormat* flipper_format) {
    { /* Valkyrie mismatch protection: reject a .sub whose Protocol != this encoder */
        FuriString* _ff_proto = furi_string_alloc();
        flipper_format_rewind(flipper_format);
        bool _ff_match = flipper_format_read_string(flipper_format, "Protocol", _ff_proto) &&
                         furi_string_equal(_ff_proto, ((SubGhzProtocolEncoderBase*)context)->protocol->name);
        furi_string_free(_ff_proto);
        if(!_ff_match) return SubGhzProtocolStatusError;
    }

    furi_assert(context);
    SubGhzProtocolEncoderRenaultV2* instance = context;
    SubGhzProtocolStatus ret = SubGhzProtocolStatusError;

    do {
        flipper_format_rewind(flipper_format);
        ret = subghz_block_generic_deserialize(&instance->generic, flipper_format);
        if(ret != SubGhzProtocolStatusOk) break;

        if(instance->generic.data_count_bit != RV2_BITS) {
            ret = SubGhzProtocolStatusErrorParserBitCount;
            break;
        }

        uint32_t tail = 0;
        flipper_format_rewind(flipper_format);
        flipper_format_read_uint32(flipper_format, "Data2", &tail, 1);
        tail &= 0x0003FFFFU;

        uint64_t gdata = instance->generic.data;

        size_t index = 0;

        bool bit0 = ((gdata >> 63) & 1) != 0;

        /* Kickoff: any level works (Reset only checks duration is short).
         * It leaves half_bit=true pending; the very next pulse (level=
         * bit0, forced by alternation) completes THAT pending half as
         * bit 0 directly -- it is one pulse, not a fresh short-short pair
         * of its own (a LONG arriving here would be treated as a
         * Manchester ERROR by this decoder, unlike Mazda V1, so bit 0 can
         * only ever be finished this way, never via the general per-bit
         * rule below). */
        instance->encoder.upload[index++] = level_duration_make(!bit0, RV2_TS);
        instance->encoder.upload[index++] = level_duration_make(bit0, RV2_TS);
        bool cur_level = !bit0; /* next pulse must alternate from the pulse that just completed bit 0 */

        for(int i = 1; i < RV2_BITS; i++) {
            bool v = (i < 64) ? (((gdata >> (63 - i)) & 1) != 0)
                               : (((tail >> (81 - i)) & 1) != 0);
            if(cur_level == v) {
                instance->encoder.upload[index++] = level_duration_make(cur_level, RV2_TL);
                cur_level = !cur_level;
            } else {
                instance->encoder.upload[index++] = level_duration_make(cur_level, RV2_TS);
                cur_level = !cur_level;
                instance->encoder.upload[index++] = level_duration_make(cur_level, RV2_TS);
                cur_level = !cur_level;
            }
        }

        instance->encoder.upload[index++] = level_duration_make(cur_level, RV2_GAP);

        instance->encoder.size_upload = index;
        instance->encoder.front = 0;
        instance->encoder.repeat = 3;
        instance->encoder.is_running = true;

        ret = SubGhzProtocolStatusOk;
    } while(false);

    return ret;
}

static const SubGhzProtocolEncoder enc_renault_v2_vt = {
    .alloc = subghz_protocol_encoder_renault_v2_alloc,
    .free = subghz_protocol_encoder_renault_v2_free,
    .deserialize = subghz_protocol_encoder_renault_v2_deserialize,
    .stop = subghz_protocol_encoder_common_stop,
    .yield = subghz_protocol_encoder_common_yield,
};

/* Plugin-local protocol object: encoder alloc points base.protocol here. */
const SubGhzProtocol subghz_protocol_renault_v2 = {
    .name = RENAULT_V2_PROTOCOL_NAME,
    .type = SubGhzProtocolTypeDynamic,
    .flag = SubGhzProtocolFlag_433 | SubGhzProtocolFlag_315 | SubGhzProtocolFlag_AM |
            SubGhzProtocolFlag_Decodable | SubGhzProtocolFlag_Load | SubGhzProtocolFlag_Save |
            SubGhzProtocolFlag_Send,
    .decoder = NULL,
    .encoder = &enc_renault_v2_vt,
};

static const SubGhzEncodePluginEntry enc_renault_v2_entry = {.name = RENAULT_V2_PROTOCOL_NAME, .encoder = &enc_renault_v2_vt};
static const FlipperAppPluginDescriptor enc_renault_v2_descriptor = {.appid = SUBGHZ_ENCODE_PLUGIN_APP_ID, .ep_api_version = SUBGHZ_ENCODE_PLUGIN_API_VERSION, .entry_point = &enc_renault_v2_entry};
const FlipperAppPluginDescriptor* enc_renault_v2_ep(void) { return &enc_renault_v2_descriptor; }
