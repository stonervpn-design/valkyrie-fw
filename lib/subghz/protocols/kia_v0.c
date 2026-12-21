#include "kia_v0.h"

#include "common.h"
#include "../encode_plugin.h"

#include "../blocks/const.h"
#include "../blocks/decoder.h"
#include "../blocks/encoder.h"
#include "../blocks/generic.h"
#include "../blocks/math.h"
#include "../blocks/custom_btn_i.h"

#define TAG "SubGhzProtocolKiaV0"

static const SubGhzBlockConst subghz_protocol_kia_const = {
    .te_short = 250,
    .te_long = 500,
    .te_delta = 100,
    .min_count_bit_for_found = 61,
};

struct SubGhzProtocolDecoderKIA {
    SubGhzProtocolDecoderBase base;

    SubGhzBlockDecoder decoder;
    SubGhzBlockGeneric generic;

    uint16_t header_count;
    uint64_t last_data; // previous CRC-valid frame, for Mitsubishi double-send detection
    uint32_t mitsu_serial; // serial of a fob seen doing the Mitsubishi double-send
    bool mitsu_known; // true once mitsu_serial is valid
};

/* Mitsubishi V0 (61-bit) vs Kia V0 discrimination — ported from the bundled ProtoPirate
 * app (applications/valkyrie/ProtoPirate/protocols/kia_v0.c). The Mitsubishi fob (e.g.
 * 2011 Pajero) sends each Kia-V0 frame TWICE: the first copy behind the normal long
 * preamble (~320 short pairs), the second copy behind a short ~80-pair preamble. So a
 * frame whose data is identical to the immediately-preceding one AND whose preamble is
 * in [72,88] pairs is the Mitsubishi repeat -> label "Mitsubishi V0"; anything else is a
 * genuine "KIA/HYU V0". Verified against the real Pajero/Outlander captures (header_count
 * = 316-319 first copy, exactly 80 on the repeat). */
#define KIA_MITSU_PREAMBLE_MIN 72
#define KIA_MITSU_PREAMBLE_MAX 88
#define KIA_MITSU_DISPLAY_NAME "Mitsubishi V0"

struct SubGhzProtocolEncoderKIA {
    SubGhzProtocolEncoderBase base;

    SubGhzProtocolBlockEncoder encoder;
    SubGhzBlockGeneric generic;
};

SUBGHZ_ASSERT_DECODER_COMMON_LAYOUT(SubGhzProtocolDecoderKIA);
SUBGHZ_ASSERT_ENCODER_GENERIC_LAYOUT(SubGhzProtocolEncoderKIA);

typedef enum {
    KIADecoderStepReset = 0,
    KIADecoderStepCheckPreambula,
    KIADecoderStepSaveDuration,
    KIADecoderStepCheckDuration,
} KIADecoderStep;

const SubGhzProtocolDecoder subghz_protocol_kia_decoder = {
    .alloc = subghz_protocol_decoder_kia_alloc,
    .free = subghz_protocol_decoder_common_free,

    .feed = subghz_protocol_decoder_kia_feed,
    .reset = subghz_protocol_decoder_common_reset,

    .get_hash_data = subghz_protocol_decoder_common_get_hash_data,
    .serialize = subghz_protocol_decoder_kia_serialize,
    .deserialize = subghz_protocol_decoder_kia_deserialize,
    .get_string = subghz_protocol_decoder_common_get_string,
};

static const SubGhzEncoderExternal subghz_protocol_kia_encoder_ext = SUBGHZ_ENCODER_EXTERNAL("enc_kia_v0");

const SubGhzProtocol subghz_protocol_kia_v0 = {
    .name = SUBGHZ_PROTOCOL_KIA_V0_NAME,
    .type = SubGhzProtocolTypeDynamic,
    .flag = SubGhzProtocolFlag_315 | SubGhzProtocolFlag_433 | SubGhzProtocolFlag_AM | SubGhzProtocolFlag_FM | SubGhzProtocolFlag_Decodable | SubGhzProtocolFlag_Load | SubGhzProtocolFlag_Save | SubGhzProtocolFlag_Send,

    .decoder = &subghz_protocol_kia_decoder,
    .encoder = &subghz_protocol_kia_encoder_ext.vtable,
};

static uint8_t kia_crc8(uint8_t* data, size_t len) {
    uint8_t crc = 0x00;
    for(size_t i = 0; i < len; i++) {
        crc ^= data[i];
        for(size_t j = 0; j < 8; j++) {
            if((crc & 0x80) != 0)
                crc = (uint8_t)((crc << 1) ^ 0x7F);
            else
                crc <<= 1;
        }
    }
    return crc;
}

static uint8_t kia_calculate_crc(uint64_t data) {
    uint8_t crc_data[6];
    crc_data[0] = (data >> 48) & 0xFF;
    crc_data[1] = (data >> 40) & 0xFF;
    crc_data[2] = (data >> 32) & 0xFF;
    crc_data[3] = (data >> 24) & 0xFF;
    crc_data[4] = (data >> 16) & 0xFF;
    crc_data[5] = (data >> 8) & 0xFF;

    return kia_crc8(crc_data, 6);
}

static bool kia_verify_crc(uint64_t data) {
    uint8_t received_crc = data & 0xFF;
    uint8_t calculated_crc = kia_calculate_crc(data);
    return (received_crc == calculated_crc);
}


void subghz_protocol_encoder_kia_set_button(void* context, uint8_t button) {
    furi_assert(context);
    SubGhzProtocolEncoderKIA* instance = context;
    instance->generic.btn = button & 0x0F;
}

void subghz_protocol_encoder_kia_set_counter(void* context, uint16_t counter) {
    furi_assert(context);
    SubGhzProtocolEncoderKIA* instance = context;
    instance->generic.cnt = counter;
}

void subghz_protocol_encoder_kia_increment_counter(void* context) {
    furi_assert(context);
    SubGhzProtocolEncoderKIA* instance = context;
    if(instance->generic.cnt < 0xFFFF) {
        instance->generic.cnt++;
    } else {
        instance->generic.cnt = 0;
    }
}

uint16_t subghz_protocol_encoder_kia_get_counter(void* context) {
    furi_assert(context);
    SubGhzProtocolEncoderKIA* instance = context;
    return instance->generic.cnt;
}

uint8_t subghz_protocol_encoder_kia_get_button(void* context) {
    furi_assert(context);
    SubGhzProtocolEncoderKIA* instance = context;
    return instance->generic.btn;
}

void* subghz_protocol_decoder_kia_alloc(SubGhzEnvironment* environment) {
    UNUSED(environment);
    SubGhzProtocolDecoderKIA* instance = subghz_protocol_decoder_common_alloc(
        sizeof(SubGhzProtocolDecoderKIA), &subghz_protocol_kia_v0);
    // common_alloc does not zero the struct — initialise the Mitsubishi double-send state
    // once here (NOT in reset, which fires between the two copies of a single press).
    instance->header_count = 0;
    instance->last_data = 0;
    instance->mitsu_serial = 0;
    instance->mitsu_known = false;
    return instance;
}

void subghz_protocol_decoder_kia_feed(void* context, bool level, uint32_t duration) {
    furi_assert(context);
    SubGhzProtocolDecoderKIA* instance = context;

    switch(instance->decoder.parser_step) {
    case KIADecoderStepReset:
        if((level) && (DURATION_DIFF(duration, subghz_protocol_kia_const.te_short) <
                       subghz_protocol_kia_const.te_delta)) {
            instance->decoder.parser_step = KIADecoderStepCheckPreambula;
            instance->decoder.te_last = duration;
            instance->header_count = 0;
        }
        break;

    case KIADecoderStepCheckPreambula:
        if(level) {
            if((DURATION_DIFF(duration, subghz_protocol_kia_const.te_short) <
                subghz_protocol_kia_const.te_delta) ||
               (DURATION_DIFF(duration, subghz_protocol_kia_const.te_long) <
                subghz_protocol_kia_const.te_delta)) {
                instance->decoder.te_last = duration;
            } else {
                instance->decoder.parser_step = KIADecoderStepReset;
            }
        } else if(
            (DURATION_DIFF(duration, subghz_protocol_kia_const.te_short) <
             subghz_protocol_kia_const.te_delta) &&
            (DURATION_DIFF(instance->decoder.te_last, subghz_protocol_kia_const.te_short) <
             subghz_protocol_kia_const.te_delta)) {

            instance->header_count++;
            break;
        } else if(
            (DURATION_DIFF(duration, subghz_protocol_kia_const.te_long) <
             subghz_protocol_kia_const.te_delta) &&
            (DURATION_DIFF(instance->decoder.te_last, subghz_protocol_kia_const.te_long) <
             subghz_protocol_kia_const.te_delta)) {

            if(instance->header_count > 15) {
                instance->decoder.parser_step = KIADecoderStepSaveDuration;
                instance->decoder.decode_data = 0;
                instance->decoder.decode_count_bit = 1;
                subghz_protocol_blocks_add_bit(&instance->decoder, 1);
            } else {
                instance->decoder.parser_step = KIADecoderStepReset;
            }
        } else {
            instance->decoder.parser_step = KIADecoderStepReset;
        }
        break;

    case KIADecoderStepSaveDuration:
        if(level) {
            if(duration >=
               (subghz_protocol_kia_const.te_long + subghz_protocol_kia_const.te_delta * 2UL)) {

                instance->decoder.parser_step = KIADecoderStepReset;
                if(instance->decoder.decode_count_bit ==
                   subghz_protocol_kia_const.min_count_bit_for_found) {
                    instance->generic.data = instance->decoder.decode_data;
                    instance->generic.data_count_bit = instance->decoder.decode_count_bit;

                    if(kia_verify_crc(instance->generic.data)) {
                        // Populate the semantic fields BEFORE firing the callback. The instance is
                        // malloc'd (not zeroed), so leaving these unset surfaces uninitialised
                        // garbage to RPC/history/dedup consumers — only the SD get_string plugin
                        // re-derived them. Layout matches decode_kia_v0.c (the .fal display path).
                        instance->generic.serial =
                            (uint32_t)((instance->generic.data >> 12) & 0x0FFFFFFFUL);
                        instance->generic.btn = (uint8_t)((instance->generic.data >> 8) & 0x0F);
                        instance->generic.cnt =
                            (uint32_t)((instance->generic.data >> 40) & 0xFFFFUL);
                        // Mitsubishi double-send detection. The fob sends each frame twice:
                        // the first copy behind a ~316-pair preamble, the second (identical)
                        // copy behind a ~80-pair preamble. Spot the repeat by (same data) +
                        // (preamble in the Mitsubishi window), then LEARN the serial: once a
                        // serial has done the double-send, label every frame from that serial
                        // "Mitsubishi V0" — including the long-preamble first copies. This
                        // matters because the history view dedups identical frames within
                        // 500ms, so without learning the serial the Mitsubishi repeat would be
                        // dropped as a duplicate of the Kia-labelled first copy. Genuine Kia
                        // fobs (different serial, no 80-pair repeat) are never learned and stay
                        // "KIA/HYU V0". (The first copy of a serial's very first press still
                        // shows as Kia — the repeat has not been seen yet — which is correct:
                        // a lone frame is indistinguishable from a genuine Kia frame.)
                        bool repeat_mitsu =
                            (instance->generic.data == instance->last_data) &&
                            (instance->header_count >= KIA_MITSU_PREAMBLE_MIN) &&
                            (instance->header_count <= KIA_MITSU_PREAMBLE_MAX);
                        if(repeat_mitsu) {
                            instance->mitsu_serial = instance->generic.serial;
                            instance->mitsu_known = true;
                        }
                        bool is_mitsu =
                            repeat_mitsu ||
                            (instance->mitsu_known &&
                             (instance->generic.serial == instance->mitsu_serial));
                        instance->last_data = instance->generic.data;
                        instance->generic.protocol_name =
                            is_mitsu ? KIA_MITSU_DISPLAY_NAME : SUBGHZ_PROTOCOL_KIA_V0_NAME;
                        if(instance->base.callback)
                            instance->base.callback(&instance->base, instance->base.context);
                    } else {
                        FURI_LOG_W(TAG, "CRC verification failed, packet rejected");
                    }
                }
                instance->decoder.decode_data = 0;
                instance->decoder.decode_count_bit = 0;
                break;
            } else {
                instance->decoder.te_last = duration;
                instance->decoder.parser_step = KIADecoderStepCheckDuration;
            }

        } else {
            instance->decoder.parser_step = KIADecoderStepReset;
        }
        break;

    case KIADecoderStepCheckDuration:
        if(!level) {
            if((DURATION_DIFF(instance->decoder.te_last, subghz_protocol_kia_const.te_short) <
                subghz_protocol_kia_const.te_delta) &&
               (DURATION_DIFF(duration, subghz_protocol_kia_const.te_short) <
                subghz_protocol_kia_const.te_delta)) {
                subghz_protocol_blocks_add_bit(&instance->decoder, 0);
                instance->decoder.parser_step = KIADecoderStepSaveDuration;
            } else if(
                (DURATION_DIFF(instance->decoder.te_last, subghz_protocol_kia_const.te_long) <
                 subghz_protocol_kia_const.te_delta) &&
                (DURATION_DIFF(duration, subghz_protocol_kia_const.te_long) <
                 subghz_protocol_kia_const.te_delta)) {
                subghz_protocol_blocks_add_bit(&instance->decoder, 1);
                instance->decoder.parser_step = KIADecoderStepSaveDuration;
            } else {
                instance->decoder.parser_step = KIADecoderStepReset;
            }
        } else {
            instance->decoder.parser_step = KIADecoderStepReset;
        }
        break;
    }
}

SubGhzProtocolStatus subghz_protocol_decoder_kia_serialize(
    void* context,
    FlipperFormat* flipper_format,
    SubGhzRadioPreset* preset) {
    furi_assert(context);
    SubGhzProtocolDecoderKIA* instance = context;
    // The display name may currently be "Mitsubishi V0" (a decoded Mitsubishi repeat), but
    // the frame IS a Kia V0 frame — always SAVE it under the real protocol name so it
    // reloads via this decoder and never collides with the separate 96-bit "Mitsubishi V0".
    const char* display_name = instance->generic.protocol_name;
    bool is_mitsu = (strcmp(display_name, KIA_MITSU_DISPLAY_NAME) == 0);
    instance->generic.protocol_name = SUBGHZ_PROTOCOL_KIA_V0_NAME;
    SubGhzProtocolStatus ret =
        subghz_block_generic_serialize(&instance->generic, flipper_format, preset);
    instance->generic.protocol_name = display_name;
    // Carry a lightweight marker so the TX screen and the Kia encoder know this is the
    // 2-button Mitsubishi double-send fob, WITHOUT changing the saved "Protocol" (which keeps
    // encoder routing, the encoder's mismatch guard, and 96-bit-"Mitsubishi V0" separation
    // intact). Genuine Kia frames never get the marker.
    if(ret == SubGhzProtocolStatusOk && is_mitsu) {
        uint32_t mitsu = 1;
        flipper_format_write_uint32(flipper_format, "Mitsu", &mitsu, 1);
    }
    return ret;
}

SubGhzProtocolStatus
    subghz_protocol_decoder_kia_deserialize(void* context, FlipperFormat* flipper_format) {
    furi_assert(context);
    SubGhzProtocolDecoderKIA* instance = context;

    SubGhzProtocolStatus ret = subghz_block_generic_deserialize(&instance->generic, flipper_format);

    if(ret == SubGhzProtocolStatusOk) {
        if(instance->generic.data_count_bit < subghz_protocol_kia_const.min_count_bit_for_found) {
            ret = SubGhzProtocolStatusErrorParserBitCount;
        } else {
            // subghz_block_generic_deserialize only restores data/bit — re-derive the semantic
            // fields from the loaded (or encoder-advanced) frame so the TX screen's Sn/Cnt/Btn
            // always match the frame actually being sent. Without this the counter display
            // stayed frozen at the originally-decoded value while the CRC tracked the advancing
            // frame, so the number on screen did not match what went out.
            instance->generic.serial =
                (uint32_t)((instance->generic.data >> 12) & 0x0FFFFFFFUL);
            instance->generic.btn = (uint8_t)((instance->generic.data >> 8) & 0x0F);
            instance->generic.cnt = (uint32_t)((instance->generic.data >> 40) & 0xFFFFUL);
            // Restore the Mitsubishi display name from the marker (set it explicitly either way
            // so a reused decoder instance never keeps a stale name from a previous frame).
            uint32_t mitsu = 0;
            flipper_format_rewind(flipper_format);
            flipper_format_read_uint32(flipper_format, "Mitsu", &mitsu, 1);
            instance->generic.protocol_name =
                mitsu ? KIA_MITSU_DISPLAY_NAME : SUBGHZ_PROTOCOL_KIA_V0_NAME;
        }
    }

    return ret;
}

