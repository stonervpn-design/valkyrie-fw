/* enc_ducato_v0.fal : SD encoder for ducato_v0 / "Fiat Ducato V0" (Valkyrie2.0
 * 2026-12-03).
 *
 * Decode-only (hop encrypted upstream), so a verbatim replay of the
 * captured 71-bit frame is legitimate (the 7-bit CRC is a genuine firmware
 * checksum, but it is simply REPLAYED along with the rest -- not
 * recomputed -- so it stays valid for a verbatim resend).
 *
 * Standard non-inverted Manchester table (same as enc_honda_v6.c /
 * enc_audi_v2.c: level=true -> ShortLow/LongLow, level=false ->
 * ShortHigh/LongHigh, confirmed from ducato_v0's own timing_type mapping).
 * Frame = key(64, "generic.data") + crc(7, "CRC" field), MSB-first, 71
 * bits total.
 *
 * Preamble: Reset needs level=true + short duration (kickoff), then
 * >=120 MORE short pulses (duration only, no level check), then ONE
 * pulse of TE_SYNC(~800us) duration (any level) to enter Data fresh with
 * man_state=Mid1 -- the sync pulse is a pure trigger, not fed through the
 * Manchester table, so bit 0 starts with full freedom (same situation as
 * Honda V6's own proven kickoff, just without needing a throwaway no-op
 * pulse since the sync pulse already serves that role). Finalizes
 * immediately at bit 71.
 */
#define subghz_protocol_encoder_common_stop enc_ducato_v0__subghz_protocol_encoder_common_stop
#define subghz_protocol_encoder_common_yield enc_ducato_v0__subghz_protocol_encoder_common_yield
#define subghz_protocol_encoder_ducato_v0_alloc enc_ducato_v0__subghz_protocol_encoder_ducato_v0_alloc
#define subghz_protocol_encoder_ducato_v0_deserialize enc_ducato_v0__subghz_protocol_encoder_ducato_v0_deserialize
#define subghz_protocol_encoder_ducato_v0_free enc_ducato_v0__subghz_protocol_encoder_ducato_v0_free
#define subghz_protocol_ducato_v0 enc_ducato_v0__subghz_protocol_ducato_v0
#include <lib/subghz/encode_plugin.h>
#include <flipper_application/flipper_application.h>
#include <string.h>
#include <lib/subghz/protocols/ducato_v0.h>
#include <lib/subghz/blocks/const.h>
#include <lib/subghz/blocks/decoder.h>
#include <lib/subghz/blocks/encoder.h>
#include <lib/subghz/blocks/generic.h>
#include <lib/subghz/blocks/math.h>
#include <lib/subghz/protocols/common.h>

#define DV0_TS       200
#define DV0_TL       400
#define DV0_TE_SYNC  800
#define DV0_PRE_N    130
#define DV0_FRAME_BITS 71
#define DV0_UPLOAD_CAP (DV0_PRE_N + 2 + DV0_FRAME_BITS * 2 + 4)

typedef struct SubGhzProtocolEncoderDucatoV0 {
    SubGhzProtocolEncoderBase base;
    SubGhzProtocolBlockEncoder encoder;
    SubGhzBlockGeneric generic;
} SubGhzProtocolEncoderDucatoV0;

void* subghz_protocol_encoder_ducato_v0_alloc(SubGhzEnvironment* environment) {
    UNUSED(environment);
    SubGhzProtocolEncoderDucatoV0* instance = malloc(sizeof(SubGhzProtocolEncoderDucatoV0));
    instance->base.protocol = &subghz_protocol_ducato_v0;
    instance->generic.protocol_name = instance->base.protocol->name;
    instance->encoder.upload = malloc(DV0_UPLOAD_CAP * sizeof(LevelDuration));
    instance->encoder.is_running = false;
    return instance;
}

void subghz_protocol_encoder_ducato_v0_free(void* context) {
    furi_assert(context);
    SubGhzProtocolEncoderDucatoV0* instance = context;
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
    subghz_protocol_encoder_ducato_v0_deserialize(void* context, FlipperFormat* flipper_format) {
    { /* Valkyrie mismatch protection: reject a .sub whose Protocol != this encoder */
        FuriString* _ff_proto = furi_string_alloc();
        flipper_format_rewind(flipper_format);
        bool _ff_match = flipper_format_read_string(flipper_format, "Protocol", _ff_proto) &&
                         furi_string_equal(_ff_proto, ((SubGhzProtocolEncoderBase*)context)->protocol->name);
        furi_string_free(_ff_proto);
        if(!_ff_match) return SubGhzProtocolStatusError;
    }

    furi_assert(context);
    SubGhzProtocolEncoderDucatoV0* instance = context;
    SubGhzProtocolStatus ret = SubGhzProtocolStatusError;

    do {
        flipper_format_rewind(flipper_format);
        ret = subghz_block_generic_deserialize(&instance->generic, flipper_format);
        if(ret != SubGhzProtocolStatusOk) break;

        if(instance->generic.data_count_bit != DV0_FRAME_BITS) {
            ret = SubGhzProtocolStatusErrorParserBitCount;
            break;
        }

        uint32_t crc = 0;
        flipper_format_rewind(flipper_format);
        flipper_format_read_uint32(flipper_format, "CRC", &crc, 1);
        uint64_t key = instance->generic.data;

        size_t index = 0;

        /* Kickoff: level=true specifically, short duration. */
        instance->encoder.upload[index++] = level_duration_make(true, DV0_TS);

        /* Preamble: DV0_PRE_N-1 more short pulses (duration-only, level
         * free), alternating from the kickoff. */
        bool plevel = false;
        for(int i = 0; i < DV0_PRE_N - 1; i++) {
            instance->encoder.upload[index++] = level_duration_make(plevel, DV0_TS);
            plevel = !plevel;
        }

        /* Sync pulse: pure trigger, any level, duration=TE_SYNC, alternating. */
        instance->encoder.upload[index++] = level_duration_make(plevel, DV0_TE_SYNC);
        bool next_after_sync = !plevel;

        /* Data starts fresh at Mid1; the sync pulse already alternated,
         * so no further level constraint applies to bit 0. Mid1/Mid0
         * state machine, matching enc_honda_v6.c's proven algorithm. */
        (void)next_after_sync;
        bool man_mid1 = true;
        for(int i = 0; i < DV0_FRAME_BITS; i++) {
            bool v = (i < 64) ? (((key >> (63 - i)) & 1) != 0)
                               : (((crc >> (6 - (i - 64))) & 1) != 0);

            if(man_mid1) {
                if(!v) {
                    instance->encoder.upload[index++] = level_duration_make(false, DV0_TL);
                    man_mid1 = false;
                } else {
                    instance->encoder.upload[index++] = level_duration_make(false, DV0_TS);
                    instance->encoder.upload[index++] = level_duration_make(true, DV0_TS);
                    man_mid1 = true;
                }
            } else {
                if(v) {
                    instance->encoder.upload[index++] = level_duration_make(true, DV0_TL);
                    man_mid1 = true;
                } else {
                    instance->encoder.upload[index++] = level_duration_make(true, DV0_TS);
                    instance->encoder.upload[index++] = level_duration_make(false, DV0_TS);
                    man_mid1 = false;
                }
            }
        }

        instance->encoder.size_upload = index;
        instance->encoder.front = 0;
        instance->encoder.repeat = 3;
        instance->encoder.is_running = true;

        ret = SubGhzProtocolStatusOk;
    } while(false);

    return ret;
}

static const SubGhzProtocolEncoder enc_ducato_v0_vt = {
    .alloc = subghz_protocol_encoder_ducato_v0_alloc,
    .free = subghz_protocol_encoder_ducato_v0_free,
    .deserialize = subghz_protocol_encoder_ducato_v0_deserialize,
    .stop = subghz_protocol_encoder_common_stop,
    .yield = subghz_protocol_encoder_common_yield,
};

/* Plugin-local protocol object: encoder alloc points base.protocol here. */
const SubGhzProtocol subghz_protocol_ducato_v0 = {
    .name = DUCATO_V0_PROTOCOL_NAME,
    .type = SubGhzProtocolTypeDynamic,
    .flag = SubGhzProtocolFlag_433 | SubGhzProtocolFlag_315 | SubGhzProtocolFlag_AM |
            SubGhzProtocolFlag_Decodable | SubGhzProtocolFlag_Load | SubGhzProtocolFlag_Save |
            SubGhzProtocolFlag_Send,
    .decoder = NULL,
    .encoder = &enc_ducato_v0_vt,
};

static const SubGhzEncodePluginEntry enc_ducato_v0_entry = {.name = DUCATO_V0_PROTOCOL_NAME, .encoder = &enc_ducato_v0_vt};
static const FlipperAppPluginDescriptor enc_ducato_v0_descriptor = {.appid = SUBGHZ_ENCODE_PLUGIN_APP_ID, .ep_api_version = SUBGHZ_ENCODE_PLUGIN_API_VERSION, .entry_point = &enc_ducato_v0_entry};
const FlipperAppPluginDescriptor* enc_ducato_v0_ep(void) { return &enc_ducato_v0_descriptor; }
