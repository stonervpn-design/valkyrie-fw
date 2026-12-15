/* enc_mazda_v1.fal : SD encoder for mazda_v1 (Valkyrie2.0 2026-12-03).
 *
 * The decoder (lib/subghz/protocols/mazda_v1.c) is decode-only, no cipher --
 * serial/btn/cnt are cleartext fields packed directly into the 71-bit frame
 * (64-bit generic.data + 7-bit "tail"), gated only by a structural check
 * (0xEC sync, button whitelist, two format markers). There is nothing to
 * re-derive or crack: a verbatim replay of the captured data+tail bits is
 * both legitimate and sufficient (the counter is in plaintext already, so
 * this is exactly what a real "no known cipher" Send does).
 *
 * Framing (half-bit Manchester-ish, from the decoder's feed()):
 *   - A LONG pulse (te_long, ~1010us) at level L directly encodes one bit
 *     with value L.
 *   - A pair of SHORT pulses (te_short, ~505us each) encodes one bit whose
 *     value is the SECOND pulse's level (the first is just a half-step).
 *   - The very first pulse of the whole capture is consumed by the
 *     decoder's Reset->Collect transition and never contributes a bit by
 *     itself (it must still be a short pulse to trigger that transition,
 *     but its level is not checked there).
 * Since a real OOK signal can only alternate level pulse-to-pulse, each bit
 * is encoded with a single long pulse when that already matches the
 * required next level (saving pulses), and with two short pulses otherwise
 * (first pulse is a throwaway level, second carries the bit) -- this keeps
 * every single physical pulse correctly alternating, including across
 * repeats, by never resetting the level-tracking state.
 */
#define subghz_protocol_encoder_common_stop enc_mazda_v1__subghz_protocol_encoder_common_stop
#define subghz_protocol_encoder_common_yield enc_mazda_v1__subghz_protocol_encoder_common_yield
#define subghz_protocol_encoder_mazda_v1_alloc enc_mazda_v1__subghz_protocol_encoder_mazda_v1_alloc
#define subghz_protocol_encoder_mazda_v1_deserialize enc_mazda_v1__subghz_protocol_encoder_mazda_v1_deserialize
#define subghz_protocol_encoder_mazda_v1_free enc_mazda_v1__subghz_protocol_encoder_mazda_v1_free
#define subghz_protocol_mazda_v1 enc_mazda_v1__subghz_protocol_mazda_v1
#include <lib/subghz/encode_plugin.h>
#include <flipper_application/flipper_application.h>
#include <string.h>
#include <lib/subghz/protocols/mazda_v1.h>
#include <lib/subghz/blocks/const.h>
#include <lib/subghz/blocks/decoder.h>
#include <lib/subghz/blocks/encoder.h>
#include <lib/subghz/blocks/generic.h>
#include <furi_hal_subghz.h>
#include <lib/subghz/blocks/math.h>
#include <lib/subghz/protocols/common.h>

#define MAZDA_V1_BITS       71
#define MAZDA_V1_REPEAT     3
#define MAZDA_V1_UPLOAD_CAP (1 + MAZDA_V1_BITS * 2 * MAZDA_V1_REPEAT)

typedef struct SubGhzProtocolEncoderMazdaV1 {
    SubGhzProtocolEncoderBase base;
    SubGhzProtocolBlockEncoder encoder;
    SubGhzBlockGeneric generic;
} SubGhzProtocolEncoderMazdaV1;

static const SubGhzBlockConst subghz_protocol_mazda_v1_const = {
    .te_short = 505,
    .te_long = 1010,
    .te_delta = 200,
    .min_count_bit_for_found = MAZDA_V1_BITS,
};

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

void* subghz_protocol_encoder_mazda_v1_alloc(SubGhzEnvironment* environment) {
    UNUSED(environment);
    SubGhzProtocolEncoderMazdaV1* instance = malloc(sizeof(SubGhzProtocolEncoderMazdaV1));
    instance->base.protocol = &subghz_protocol_mazda_v1;
    instance->generic.protocol_name = instance->base.protocol->name;
    instance->encoder.upload = malloc(MAZDA_V1_UPLOAD_CAP * sizeof(LevelDuration));
    instance->encoder.is_running = false;
    return instance;
}

void subghz_protocol_encoder_mazda_v1_free(void* context) {
    furi_assert(context);
    SubGhzProtocolEncoderMazdaV1* instance = context;
    if(instance->encoder.upload) free(instance->encoder.upload);
    free(instance);
}

SubGhzProtocolStatus
    subghz_protocol_encoder_mazda_v1_deserialize(void* context, FlipperFormat* flipper_format) {
    { /* Valkyrie mismatch protection: reject a .sub whose Protocol != this encoder */
        FuriString* _ff_proto = furi_string_alloc();
        flipper_format_rewind(flipper_format);
        bool _ff_match = flipper_format_read_string(flipper_format, "Protocol", _ff_proto) &&
                         furi_string_equal(_ff_proto, ((SubGhzProtocolEncoderBase*)context)->protocol->name);
        furi_string_free(_ff_proto);
        if(!_ff_match) return SubGhzProtocolStatusError;
    }

    furi_assert(context);
    SubGhzProtocolEncoderMazdaV1* instance = context;
    SubGhzProtocolStatus ret = SubGhzProtocolStatusError;

    do {
        flipper_format_rewind(flipper_format);
        ret = subghz_block_generic_deserialize(&instance->generic, flipper_format);
        if(ret != SubGhzProtocolStatusOk) break;

        /* Roll the 5-bit counter (frame bits 49..53, cleartext per the decoder, no checksum) so
           each press sends a fresh code, like the real fob. Layout (data MSB-first, fbN = data
           bit 63-N): cnt = (fb53^fb49)<<4 | fb50<<3 | fb51<<2 | fb52<<1 | fb53. */
        {
            uint8_t fb49 = (instance->generic.data >> (63 - 49)) & 1;
            uint8_t fb50 = (instance->generic.data >> (63 - 50)) & 1;
            uint8_t fb51 = (instance->generic.data >> (63 - 51)) & 1;
            uint8_t fb52 = (instance->generic.data >> (63 - 52)) & 1;
            uint8_t fb53 = (instance->generic.data >> (63 - 53)) & 1;
            uint8_t cnt = (uint8_t)(((fb53 ^ fb49) << 4) | (fb50 << 3) | (fb51 << 2) |
                                    (fb52 << 1) | fb53);
            uint32_t override_cnt = 0U;
            if(subghz_block_generic_global_counter_override_get(&override_cnt)) {
                cnt = (uint8_t)(override_cnt & 0x1FU);
            } else {
                uint32_t step = (uint32_t)furi_hal_subghz_get_rolling_counter_mult();
                if(step == 0U) step = 1U;
                cnt = (uint8_t)((cnt + step) & 0x1FU);
            }
            uint8_t n_fb53 = cnt & 1;
            uint8_t n_fb52 = (cnt >> 1) & 1;
            uint8_t n_fb51 = (cnt >> 2) & 1;
            uint8_t n_fb50 = (cnt >> 3) & 1;
            uint8_t n_fb49 = (uint8_t)(((cnt >> 4) & 1) ^ n_fb53);
            uint64_t d = instance->generic.data;
            d = (d & ~((uint64_t)1 << (63 - 49))) | ((uint64_t)n_fb49 << (63 - 49));
            d = (d & ~((uint64_t)1 << (63 - 50))) | ((uint64_t)n_fb50 << (63 - 50));
            d = (d & ~((uint64_t)1 << (63 - 51))) | ((uint64_t)n_fb51 << (63 - 51));
            d = (d & ~((uint64_t)1 << (63 - 52))) | ((uint64_t)n_fb52 << (63 - 52));
            d = (d & ~((uint64_t)1 << (63 - 53))) | ((uint64_t)n_fb53 << (63 - 53));
            instance->generic.data = d;
            instance->generic.cnt = cnt;
            uint8_t key_be[8];
            for(int i = 0; i < 8; i++) key_be[i] = (uint8_t)(d >> (56 - 8 * i));
            flipper_format_rewind(flipper_format);
            flipper_format_insert_or_update_hex(flipper_format, "Key", key_be, 8);
        }

        uint32_t tail = 0;
        flipper_format_rewind(flipper_format);
        flipper_format_read_uint32(flipper_format, "Tail", &tail, 1);
        tail &= 0x7F;

        uint64_t data = instance->generic.data;

        size_t index = 0;
        /* Kickoff pulse: just needs to be "short" to trip the decoder's
         * Reset->Collect transition. Its level doesn't matter there, but we
         * choose it as the complement of the frame's first bit so that
         * bit 0 can cleanly use the single-long-pulse encoding below
         * without the kickoff's pending half-bit state interfering. */
        bool bit0 = (data >> 63) & 1;
        bool cur_level = !bit0;
        instance->encoder.upload[index++] = level_duration_make(cur_level, subghz_protocol_mazda_v1_const.te_short);
        cur_level = !cur_level;

        for(int rep = 0; rep < MAZDA_V1_REPEAT; rep++) {
            for(int i = 0; i < MAZDA_V1_BITS; i++) {
                bool v = (i < 64) ? (((data >> (63 - i)) & 1) != 0)
                                  : (((tail >> (70 - i)) & 1) != 0);
                if(cur_level == v) {
                    instance->encoder.upload[index++] =
                        level_duration_make(cur_level, subghz_protocol_mazda_v1_const.te_long);
                    cur_level = !cur_level;
                } else {
                    instance->encoder.upload[index++] =
                        level_duration_make(cur_level, subghz_protocol_mazda_v1_const.te_short);
                    cur_level = !cur_level;
                    instance->encoder.upload[index++] =
                        level_duration_make(cur_level, subghz_protocol_mazda_v1_const.te_short);
                    cur_level = !cur_level;
                }
            }
        }

        instance->encoder.size_upload = index;
        instance->encoder.front = 0;
        instance->encoder.repeat = 1;
        instance->encoder.is_running = true;

        ret = SubGhzProtocolStatusOk;
    } while(false);

    return ret;
}

static const SubGhzProtocolEncoder enc_mazda_v1_vt = {
    .alloc = subghz_protocol_encoder_mazda_v1_alloc,
    .free = subghz_protocol_encoder_mazda_v1_free,
    .deserialize = subghz_protocol_encoder_mazda_v1_deserialize,
    .stop = subghz_protocol_encoder_common_stop,
    .yield = subghz_protocol_encoder_common_yield,
};

/* Plugin-local protocol object: encoder alloc points base.protocol here. */
const SubGhzProtocol subghz_protocol_mazda_v1 = {
    .name = MAZDA_V1_PROTOCOL_NAME,
    .type = SubGhzProtocolTypeDynamic,
    .flag = SubGhzProtocolFlag_433 | SubGhzProtocolFlag_315 | SubGhzProtocolFlag_AM |
            SubGhzProtocolFlag_Decodable | SubGhzProtocolFlag_Load | SubGhzProtocolFlag_Save |
            SubGhzProtocolFlag_Send,
    .decoder = NULL,
    .encoder = &enc_mazda_v1_vt,
};

static const SubGhzEncodePluginEntry enc_mazda_v1_entry = {.name = MAZDA_V1_PROTOCOL_NAME, .encoder = &enc_mazda_v1_vt};
static const FlipperAppPluginDescriptor enc_mazda_v1_descriptor = {.appid = SUBGHZ_ENCODE_PLUGIN_APP_ID, .ep_api_version = SUBGHZ_ENCODE_PLUGIN_API_VERSION, .entry_point = &enc_mazda_v1_entry};
const FlipperAppPluginDescriptor* enc_mazda_v1_ep(void) { return &enc_mazda_v1_descriptor; }
