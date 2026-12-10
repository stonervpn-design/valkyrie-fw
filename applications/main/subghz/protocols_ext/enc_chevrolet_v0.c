/* enc_chevrolet_v0.fal : SD encoder for chevrolet_v0 (Valkyrie2.0 2026-12-03).
 *
 * Decode-only (36-bit hop encrypted upstream), so a verbatim replay of
 * the captured frame is legitimate. Like VAG Polo, the preamble is
 * ITSELF Manchester-decoded continuously (an exact 32-bit shift-register
 * match against 0xAAAAAAAB), not raw-duration-counted, so this encoder
 * emits one continuous 128-bit Manchester stream (32-bit preamble word +
 * 96-bit payload = generic.data(64) + Seed(32)).
 *
 * Two inversions compound here, both confirmed from the real source:
 * (1) chevrolet_v0_event() uses the SAME inverted level mapping as
 *     enc_honda_v5.c / enc_vag_polo.c (level=true -> ShortLow/LongLow);
 * (2) the protocol then inverts AGAIN after manchester_advance()
 *     ("data = mbit ? 0 : 1" -- IEEE-802.3 inversion). Net effect: the
 *     raw manchester_advance() bit (call it mbit) must equal the
 *     COMPLEMENT of the actual desired data bit, so this reuses the
 *     exact enc_vag_polo.c per-bit state machine but is handed !bit
 *     instead of bit at every position.
 *
 * Kickoff: Reset accepts any non-reset event and falls through to
 * process it as the first preamble pulse; level=true + short duration
 * resolves to Mid1+ShortLow under the inverted mapping, a verified
 * no-op (same proof as VAG Polo's kickoff), so bit 0 of the 128-bit
 * stream starts cleanly. Finalizes immediately at bit 96 of the payload
 * phase. A trailing gap pulse is appended (lesson learned from Lexus
 * V0): without one, encoder.repeat's loop-back joins this cycle's last
 * pulse directly to the next cycle's first, and if they land on the
 * same level the harness's adjacent-same-level merge corrupts the
 * boundary.
 */
#define subghz_protocol_encoder_common_stop enc_chevrolet_v0__subghz_protocol_encoder_common_stop
#define subghz_protocol_encoder_common_yield enc_chevrolet_v0__subghz_protocol_encoder_common_yield
#define subghz_protocol_encoder_chevrolet_v0_alloc enc_chevrolet_v0__subghz_protocol_encoder_chevrolet_v0_alloc
#define subghz_protocol_encoder_chevrolet_v0_deserialize enc_chevrolet_v0__subghz_protocol_encoder_chevrolet_v0_deserialize
#define subghz_protocol_encoder_chevrolet_v0_free enc_chevrolet_v0__subghz_protocol_encoder_chevrolet_v0_free
#define subghz_protocol_chevrolet_v0 enc_chevrolet_v0__subghz_protocol_chevrolet_v0
#include <lib/subghz/encode_plugin.h>
#include <flipper_application/flipper_application.h>
#include <string.h>
#include <lib/subghz/protocols/chevrolet_v0.h>
#include <lib/subghz/blocks/const.h>
#include <lib/subghz/blocks/decoder.h>
#include <lib/subghz/blocks/encoder.h>
#include <lib/subghz/blocks/generic.h>
#include <lib/subghz/blocks/math.h>
#include <lib/subghz/protocols/common.h>

#define CV0_TS       120
#define CV0_TL       240
#define CV0_GAP      3000
#define CV0_PREAMBLE_WORD 0xAAAAAAABUL
#define CV0_BITS     128 /* 32 preamble + 96 payload */
#define CV0_UPLOAD_CAP (1 + CV0_BITS * 2 + 2)

typedef struct SubGhzProtocolEncoderChevroletV0 {
    SubGhzProtocolEncoderBase base;
    SubGhzProtocolBlockEncoder encoder;
    SubGhzBlockGeneric generic;
} SubGhzProtocolEncoderChevroletV0;

void* subghz_protocol_encoder_chevrolet_v0_alloc(SubGhzEnvironment* environment) {
    UNUSED(environment);
    SubGhzProtocolEncoderChevroletV0* instance = malloc(sizeof(SubGhzProtocolEncoderChevroletV0));
    instance->base.protocol = &subghz_protocol_chevrolet_v0;
    instance->generic.protocol_name = instance->base.protocol->name;
    instance->encoder.upload = malloc(CV0_UPLOAD_CAP * sizeof(LevelDuration));
    instance->encoder.is_running = false;
    return instance;
}

void subghz_protocol_encoder_chevrolet_v0_free(void* context) {
    furi_assert(context);
    SubGhzProtocolEncoderChevroletV0* instance = context;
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
    subghz_protocol_encoder_chevrolet_v0_deserialize(void* context, FlipperFormat* flipper_format) {
    { /* Valkyrie mismatch protection: reject a .sub whose Protocol != this encoder */
        FuriString* _ff_proto = furi_string_alloc();
        flipper_format_rewind(flipper_format);
        bool _ff_match = flipper_format_read_string(flipper_format, "Protocol", _ff_proto) &&
                         furi_string_equal(_ff_proto, ((SubGhzProtocolEncoderBase*)context)->protocol->name);
        furi_string_free(_ff_proto);
        if(!_ff_match) return SubGhzProtocolStatusError;
    }

    furi_assert(context);
    SubGhzProtocolEncoderChevroletV0* instance = context;
    SubGhzProtocolStatus ret = SubGhzProtocolStatusError;

    do {
        flipper_format_rewind(flipper_format);
        ret = subghz_block_generic_deserialize(&instance->generic, flipper_format);
        if(ret != SubGhzProtocolStatusOk) break;

        if(instance->generic.data_count_bit != 96) {
            ret = SubGhzProtocolStatusErrorParserBitCount;
            break;
        }

        uint32_t seed = 0;
        flipper_format_rewind(flipper_format);
        flipper_format_read_uint32(flipper_format, "Seed", &seed, 1);
        uint64_t gdata = instance->generic.data;

        size_t index = 0;

        /* Kickoff: level=true, short duration. */
        instance->encoder.upload[index++] = level_duration_make(true, CV0_TS);

        bool man_mid1 = true;
        for(int i = 0; i < CV0_BITS; i++) {
            bool actual_bit;
            if(i < 32) {
                actual_bit = ((CV0_PREAMBLE_WORD >> (31 - i)) & 1) != 0;
            } else {
                int p = i - 32; /* 0..95 */
                actual_bit = (p < 64) ? (((gdata >> (63 - p)) & 1) != 0)
                                       : (((seed >> (31 - (p - 64))) & 1) != 0);
            }
            bool v = !actual_bit; /* target raw manchester_advance() bit */

            /* Inverted mapping, same state machine as enc_vag_polo.c /
             * enc_honda_v5.c. */
            if(man_mid1) {
                if(!v) {
                    instance->encoder.upload[index++] = level_duration_make(false, CV0_TL);
                    man_mid1 = false;
                } else {
                    instance->encoder.upload[index++] = level_duration_make(false, CV0_TS);
                    instance->encoder.upload[index++] = level_duration_make(true, CV0_TS);
                    man_mid1 = true;
                }
            } else {
                if(v) {
                    instance->encoder.upload[index++] = level_duration_make(true, CV0_TL);
                    man_mid1 = true;
                } else {
                    instance->encoder.upload[index++] = level_duration_make(true, CV0_TS);
                    instance->encoder.upload[index++] = level_duration_make(false, CV0_TS);
                    man_mid1 = false;
                }
            }
        }

        /* Trailing gap: prevents a same-level merge at the repeat-cycle
         * boundary (see enc_lexus_v0.c for the full explanation). Use
         * whichever level the last pulse ended on. */
        bool cv0_last_level =
            level_duration_get_level(instance->encoder.upload[index - 1]);
        instance->encoder.upload[index++] =
            level_duration_make(cv0_last_level ? false : true, CV0_GAP);

        instance->encoder.size_upload = index;
        instance->encoder.front = 0;
        instance->encoder.repeat = 3;
        instance->encoder.is_running = true;

        ret = SubGhzProtocolStatusOk;
    } while(false);

    return ret;
}

static const SubGhzProtocolEncoder enc_chevrolet_v0_vt = {
    .alloc = subghz_protocol_encoder_chevrolet_v0_alloc,
    .free = subghz_protocol_encoder_chevrolet_v0_free,
    .deserialize = subghz_protocol_encoder_chevrolet_v0_deserialize,
    .stop = subghz_protocol_encoder_common_stop,
    .yield = subghz_protocol_encoder_common_yield,
};

/* Plugin-local protocol object: encoder alloc points base.protocol here. */
const SubGhzProtocol subghz_protocol_chevrolet_v0 = {
    .name = CHEVROLET_V0_PROTOCOL_NAME,
    .type = SubGhzProtocolTypeDynamic,
    .flag = SubGhzProtocolFlag_433 | SubGhzProtocolFlag_315 | SubGhzProtocolFlag_AM |
            SubGhzProtocolFlag_Decodable | SubGhzProtocolFlag_Load | SubGhzProtocolFlag_Save |
            SubGhzProtocolFlag_Send,
    .decoder = NULL,
    .encoder = &enc_chevrolet_v0_vt,
};

static const SubGhzEncodePluginEntry enc_chevrolet_v0_entry = {.name = CHEVROLET_V0_PROTOCOL_NAME, .encoder = &enc_chevrolet_v0_vt};
static const FlipperAppPluginDescriptor enc_chevrolet_v0_descriptor = {.appid = SUBGHZ_ENCODE_PLUGIN_APP_ID, .ep_api_version = SUBGHZ_ENCODE_PLUGIN_API_VERSION, .entry_point = &enc_chevrolet_v0_entry};
const FlipperAppPluginDescriptor* enc_chevrolet_v0_ep(void) { return &enc_chevrolet_v0_descriptor; }
