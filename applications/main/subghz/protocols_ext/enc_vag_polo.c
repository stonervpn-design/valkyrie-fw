/* enc_vag_polo.fal : SD encoder for vag_polo (Valkyrie2.0 2026-12-03).
 *
 * Decode-only (rolling part encrypted upstream), so a verbatim replay of
 * the captured frame is legitimate. Unlike most other protocols here, the
 * preamble (32 cleartext '1' bits) and 16-bit sync (0x3F91) are THEMSELVES
 * Manchester-decoded continuously, not raw-duration-counted -- so this
 * encoder emits one continuous 128-bit Manchester stream (32 ones + 16-bit
 * sync + 80-bit payload = Hdr(16) + generic.data(64)) using the same
 * state-based rule as enc_honda_v6.c, but with vag_polo_event()'s INVERTED
 * level mapping (level=true -> ShortLow, matching Honda V5's convention,
 * not Honda V6's) -- confirmed from the real source, not assumed.
 *
 * Kickoff: Reset requires level=true specifically (not either level) plus
 * a short duration; from Mid1 with this inverted mapping that resolves to
 * ShortLow, a verified no-op (same as Honda V5's kickoff), so bit 0 of the
 * 128-bit stream starts cleanly. Finalizes immediately at bit 80 of the
 * payload phase (128 total Manchester bits in), no terminator needed.
 */
#define subghz_protocol_encoder_common_stop enc_vag_polo__subghz_protocol_encoder_common_stop
#define subghz_protocol_encoder_common_yield enc_vag_polo__subghz_protocol_encoder_common_yield
#define subghz_protocol_encoder_vag_polo_alloc enc_vag_polo__subghz_protocol_encoder_vag_polo_alloc
#define subghz_protocol_encoder_vag_polo_deserialize enc_vag_polo__subghz_protocol_encoder_vag_polo_deserialize
#define subghz_protocol_encoder_vag_polo_free enc_vag_polo__subghz_protocol_encoder_vag_polo_free
#define subghz_protocol_vag_polo enc_vag_polo__subghz_protocol_vag_polo
#include <lib/subghz/encode_plugin.h>
#include <flipper_application/flipper_application.h>
#include <string.h>
#include <lib/subghz/protocols/vag_polo.h>
#include <lib/subghz/blocks/const.h>
#include <lib/subghz/blocks/decoder.h>
#include <lib/subghz/blocks/encoder.h>
#include <lib/subghz/blocks/generic.h>
#include <lib/subghz/blocks/math.h>
#include <lib/subghz/protocols/common.h>

#define VP_TS       300
#define VP_TL       590
#define VP_SYNC     0x3F91U
#define VP_PRE_ONES 32
#define VP_BITS     128 /* 32 ones + 16 sync + 80 payload */
#define VP_UPLOAD_CAP (1 + VP_BITS * 2)

typedef struct SubGhzProtocolEncoderVagPolo {
    SubGhzProtocolEncoderBase base;
    SubGhzProtocolBlockEncoder encoder;
    SubGhzBlockGeneric generic;
} SubGhzProtocolEncoderVagPolo;

void* subghz_protocol_encoder_vag_polo_alloc(SubGhzEnvironment* environment) {
    UNUSED(environment);
    SubGhzProtocolEncoderVagPolo* instance = malloc(sizeof(SubGhzProtocolEncoderVagPolo));
    instance->base.protocol = &subghz_protocol_vag_polo;
    instance->generic.protocol_name = instance->base.protocol->name;
    instance->encoder.upload = malloc(VP_UPLOAD_CAP * sizeof(LevelDuration));
    instance->encoder.is_running = false;
    return instance;
}

void subghz_protocol_encoder_vag_polo_free(void* context) {
    furi_assert(context);
    SubGhzProtocolEncoderVagPolo* instance = context;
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
    subghz_protocol_encoder_vag_polo_deserialize(void* context, FlipperFormat* flipper_format) {
    { /* Valkyrie mismatch protection: reject a .sub whose Protocol != this encoder */
        FuriString* _ff_proto = furi_string_alloc();
        flipper_format_rewind(flipper_format);
        bool _ff_match = flipper_format_read_string(flipper_format, "Protocol", _ff_proto) &&
                         furi_string_equal(_ff_proto, ((SubGhzProtocolEncoderBase*)context)->protocol->name);
        furi_string_free(_ff_proto);
        if(!_ff_match) return SubGhzProtocolStatusError;
    }

    furi_assert(context);
    SubGhzProtocolEncoderVagPolo* instance = context;
    SubGhzProtocolStatus ret = SubGhzProtocolStatusError;

    do {
        flipper_format_rewind(flipper_format);
        ret = subghz_block_generic_deserialize(&instance->generic, flipper_format);
        if(ret != SubGhzProtocolStatusOk) break;

        if(instance->generic.data_count_bit != 80) {
            ret = SubGhzProtocolStatusErrorParserBitCount;
            break;
        }

        uint32_t hdr = 0;
        flipper_format_rewind(flipper_format);
        flipper_format_read_uint32(flipper_format, "Hdr", &hdr, 1);
        uint64_t code = instance->generic.data;

        size_t index = 0;

        /* Kickoff: level=true specifically, short duration. */
        instance->encoder.upload[index++] = level_duration_make(true, VP_TS);

        bool man_mid1 = true;
        for(int i = 0; i < VP_BITS; i++) {
            bool v;
            if(i < VP_PRE_ONES) {
                v = true;
            } else if(i < VP_PRE_ONES + 16) {
                v = ((VP_SYNC >> (15 - (i - VP_PRE_ONES))) & 1) != 0;
            } else {
                int p = i - VP_PRE_ONES - 16; /* 0..79 */
                v = (p < 16) ? (((hdr >> (15 - p)) & 1) != 0)
                              : (((code >> (63 - (p - 16))) & 1) != 0);
            }

            /* Inverted mapping (vag_polo_event): level=true -> ShortLow/
             * LongLow, level=false -> ShortHigh/LongHigh -- opposite of
             * enc_honda_v6.c's table, same as enc_honda_v5.c's. */
            if(man_mid1) {
                if(!v) {
                    instance->encoder.upload[index++] = level_duration_make(false, VP_TL);
                    man_mid1 = false;
                } else {
                    instance->encoder.upload[index++] = level_duration_make(false, VP_TS);
                    instance->encoder.upload[index++] = level_duration_make(true, VP_TS);
                    man_mid1 = true;
                }
            } else {
                if(v) {
                    instance->encoder.upload[index++] = level_duration_make(true, VP_TL);
                    man_mid1 = true;
                } else {
                    instance->encoder.upload[index++] = level_duration_make(true, VP_TS);
                    instance->encoder.upload[index++] = level_duration_make(false, VP_TS);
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

static const SubGhzProtocolEncoder enc_vag_polo_vt = {
    .alloc = subghz_protocol_encoder_vag_polo_alloc,
    .free = subghz_protocol_encoder_vag_polo_free,
    .deserialize = subghz_protocol_encoder_vag_polo_deserialize,
    .stop = subghz_protocol_encoder_common_stop,
    .yield = subghz_protocol_encoder_common_yield,
};

/* Plugin-local protocol object: encoder alloc points base.protocol here. */
const SubGhzProtocol subghz_protocol_vag_polo = {
    .name = VAG_POLO_PROTOCOL_NAME,
    .type = SubGhzProtocolTypeDynamic,
    .flag = SubGhzProtocolFlag_433 | SubGhzProtocolFlag_315 | SubGhzProtocolFlag_AM |
            SubGhzProtocolFlag_Decodable | SubGhzProtocolFlag_Load | SubGhzProtocolFlag_Save |
            SubGhzProtocolFlag_Send,
    .decoder = NULL,
    .encoder = &enc_vag_polo_vt,
};

static const SubGhzEncodePluginEntry enc_vag_polo_entry = {.name = VAG_POLO_PROTOCOL_NAME, .encoder = &enc_vag_polo_vt};
static const FlipperAppPluginDescriptor enc_vag_polo_descriptor = {.appid = SUBGHZ_ENCODE_PLUGIN_APP_ID, .ep_api_version = SUBGHZ_ENCODE_PLUGIN_API_VERSION, .entry_point = &enc_vag_polo_entry};
const FlipperAppPluginDescriptor* enc_vag_polo_ep(void) { return &enc_vag_polo_descriptor; }
