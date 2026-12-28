/* enc_hitag2.fal : SD encoder for hitag2 (USENIX-2016 Ford-Ka/Fiat RKE). Valkyrie2.0.
 *
 * FULL ROLLING EMULATION. The 103-bit Hitag2 RKE frame is
 *   [marker 0x0001:16][UID:32][btn:4][lctr:10][ks:32][0:1][chk:8]
 * where ks is a 32-bit Hitag2 keystream over the 48-bit per-remote key and the
 * (uid, button, counter) IV, and lctr is the low 10 bits of the 28-bit rolling
 * counter. Once the key is recovered (valkyrie_hitag2_hell → "Hitag2 Key" +
 * "Hitag2 Epoch" written into the .sub, or hitag2_key_db by UID), we advance the
 * counter, recompute ks with the in-tree Hitag2 authenticator, rebuild the frame
 * + checksum and persist — a genuine roll, not a replay. With no key we fall back
 * to replaying the stored keystream so the plugin always transmits a valid frame.
 */
/* plugin-unique globals (fbt also links plugin sources into firmware.elf) */
#define subghz_protocol_hitag2 enc_hitag2__subghz_protocol_hitag2
#define subghz_protocol_encoder_common_free enc_hitag2__subghz_protocol_encoder_common_free
#define subghz_protocol_encoder_common_yield enc_hitag2__subghz_protocol_encoder_common_yield
#include <lib/subghz/encode_plugin.h>
#include <flipper_application/flipper_application.h>
#include <string.h>
#include <lib/subghz/protocols/hitag2.h>
#include <lib/subghz/protocols/hitag2_key_db.h>
#include <lib/subghz/blocks/const.h>
#include <lib/subghz/blocks/decoder.h>
#include <lib/subghz/blocks/encoder.h>
#include <lib/subghz/blocks/generic.h>
#include <lib/subghz/blocks/math.h>
#include <lib/subghz/blocks/custom_btn_i.h>
#include <furi.h>
#include <furi_hal.h>
#include <lib/subghz/protocols/common.h>

#define TAG "SubGhzProtocolHitag2Enc"

#define HITAG2_ENC_DATA_BITS   103U
#define HITAG2_ENC_FRAME_BYTES 13U /* 104 bits; frame uses 103 */
#define HITAG2_ENC_TE_SHORT    240U
#define HITAG2_ENC_TE_LONG     480U
#define HITAG2_ENC_PREAMBLE_BITS 12U
#define HITAG2_ENC_GAP_US      6000U
#define HITAG2_ENC_DEFAULT_REPEAT 6U
/* worst case pulses: (preamble + 103) bits * 2 half-bits + lead + gap */
#define HITAG2_ENC_UPLOAD_CAPACITY 512U

#define HITAG2_KEY_FIELD   "Hitag2 Key"
#define HITAG2_EPOCH_FIELD "Hitag2 Epoch"
#define HITAG2_KS_FIELD    "Ks"

struct SubGhzProtocolEncoderHitag2 {
    SubGhzProtocolEncoderBase base;
    SubGhzProtocolBlockEncoder encoder;
    SubGhzBlockGeneric generic;

    uint32_t uid;
    uint8_t button;
    uint16_t lctr; /* low 10 bits of counter = control */
    uint32_t epoch; /* high 18 bits of counter */
    uint32_t ks; /* 32-bit keystream (recomputed when rolling, else stored) */
    uint8_t key[6];
    bool have_key;
    uint8_t frame[HITAG2_ENC_FRAME_BYTES];
};

static const SubGhzBlockConst subghz_protocol_hitag2_enc_const = {
    .te_short = HITAG2_ENC_TE_SHORT,
    .te_long = HITAG2_ENC_TE_LONG,
    .te_delta = 120,
    .min_count_bit_for_found = HITAG2_ENC_DATA_BITS,
};

/* ------------------------------------------------------------------ */
/* Hitag2 authenticator (identical cipher to enc_fiat_v1 /            */
/* hitag2_core.c hitag2_fiat_full_auth; self-tested in firmware).     */
/* ------------------------------------------------------------------ */

static uint8_t hitag2_enc_truth(uint32_t table, uint8_t index) {
    return (uint8_t)((table >> index) & 1U);
}

static uint8_t hitag2_enc_fi(uint8_t a, uint8_t b, uint8_t c, uint8_t d) {
    return (uint8_t)((a << 3U) | (b << 2U) | (c << 1U) | d);
}

static uint8_t hitag2_enc_byte_bit(uint8_t byte, uint8_t bit) {
    return (uint8_t)((byte >> bit) & 1U);
}

static uint8_t hitag2_enc_filter(const uint8_t state[6]) {
    uint8_t group = 0U;
    group |= hitag2_enc_truth(
        0x2c79U,
        hitag2_enc_fi(
            hitag2_enc_byte_bit(state[0], 1U),
            hitag2_enc_byte_bit(state[0], 2U),
            hitag2_enc_byte_bit(state[0], 4U),
            hitag2_enc_byte_bit(state[0], 5U)));
    group |= (uint8_t)(hitag2_enc_truth(
                           0x6671U,
                           hitag2_enc_fi(
                               hitag2_enc_byte_bit(state[1], 0U),
                               hitag2_enc_byte_bit(state[1], 1U),
                               hitag2_enc_byte_bit(state[1], 3U),
                               hitag2_enc_byte_bit(state[1], 7U)))
                       << 1U);
    group |= (uint8_t)(hitag2_enc_truth(
                           0x6671U,
                           hitag2_enc_fi(
                               hitag2_enc_byte_bit(state[3], 5U),
                               hitag2_enc_byte_bit(state[2], 0U),
                               hitag2_enc_byte_bit(state[2], 2U),
                               hitag2_enc_byte_bit(state[2], 6U)))
                       << 2U);
    group |= (uint8_t)(hitag2_enc_truth(
                           0x6671U,
                           hitag2_enc_fi(
                               hitag2_enc_byte_bit(state[4], 6U),
                               hitag2_enc_byte_bit(state[3], 0U),
                               hitag2_enc_byte_bit(state[3], 2U),
                               hitag2_enc_byte_bit(state[3], 3U)))
                       << 3U);
    group |= (uint8_t)(hitag2_enc_truth(
                           0x2c79U,
                           hitag2_enc_fi(
                               hitag2_enc_byte_bit(state[5], 1U),
                               hitag2_enc_byte_bit(state[5], 3U),
                               hitag2_enc_byte_bit(state[5], 4U),
                               hitag2_enc_byte_bit(state[4], 5U)))
                       << 4U);
    return hitag2_enc_truth(0x7907287bUL, group);
}

static uint8_t hitag2_enc_parity8(uint8_t value) {
    value ^= (uint8_t)(value >> 4U);
    value ^= (uint8_t)(value >> 2U);
    value ^= (uint8_t)(value >> 1U);
    return value & 1U;
}

static uint8_t hitag2_enc_feedback(const uint8_t state[6]) {
    static const uint8_t masks[6] = {0xb3U, 0x80U, 0x83U, 0x22U, 0x00U, 0x73U};
    uint8_t feedback = 0U;
    for(uint8_t i = 0U; i < 6U; i++) {
        feedback ^= hitag2_enc_parity8((uint8_t)(state[i] & masks[i]));
    }
    return feedback & 1U;
}

static void hitag2_enc_shift(uint8_t state[6], uint8_t input) {
    for(uint8_t i = 0U; i < 5U; i++) {
        state[i] = (uint8_t)((state[i] << 1U) | (state[i + 1U] >> 7U));
    }
    state[5] = (uint8_t)((state[5] << 1U) | (input & 1U));
}

static uint8_t hitag2_enc_input_bit_u32_be(uint32_t value, uint8_t index) {
    return (uint8_t)((value >> (31U - index)) & 1U);
}

static uint8_t hitag2_enc_input_bit_bytes_be(const uint8_t* bytes, uint8_t index) {
    return (uint8_t)((bytes[index >> 3U] >> (7U - (index & 7U))) & 1U);
}

static uint32_t hitag2_enc_generate_authenticator(
    uint32_t uid,
    uint8_t button,
    uint16_t control,
    const uint8_t key[6],
    uint32_t epoch) {
    uint8_t state[6] = {
        (uint8_t)(uid >> 24U),
        (uint8_t)(uid >> 16U),
        (uint8_t)(uid >> 8U),
        (uint8_t)uid,
        key[4],
        key[5],
    };

    const uint32_t iv = ((epoch & 0x3FFFFUL) << 14U) | (((uint32_t)control & 0x03FFUL) << 4U) |
                        ((uint32_t)button & 0x0FUL);

    for(uint8_t i = 0U; i < 32U; i++) {
        const uint8_t input = hitag2_enc_input_bit_u32_be(iv, i) ^
                              hitag2_enc_input_bit_bytes_be(key, i) ^ hitag2_enc_filter(state);
        hitag2_enc_shift(state, input);
    }

    uint32_t authenticator = 0U;
    for(uint8_t i = 0U; i < 32U; i++) {
        authenticator = (authenticator << 1U) | hitag2_enc_filter(state);
        hitag2_enc_shift(state, hitag2_enc_feedback(state));
    }
    return authenticator;
}

/* ------------------------------------------------------------------ */
/* 103-bit frame builder — bit layout mirrors the decoder exactly.    */
/* ------------------------------------------------------------------ */

static void hitag2_enc_set_bit(uint8_t* buf, uint32_t idx, uint8_t val) {
    if(val)
        buf[idx >> 3U] |= (uint8_t)(0x80U >> (idx & 7U));
    else
        buf[idx >> 3U] &= (uint8_t)~(0x80U >> (idx & 7U));
}

static uint8_t hitag2_enc_get_bit(const uint8_t* buf, uint32_t idx) {
    return (uint8_t)((buf[idx >> 3U] >> (7U - (idx & 7U))) & 1U);
}

static void hitag2_enc_put_field(uint8_t* buf, uint32_t at, uint32_t value, uint8_t nbits) {
    for(uint8_t i = 0U; i < nbits; i++) {
        hitag2_enc_set_bit(buf, at + i, (uint8_t)((value >> (nbits - 1U - i)) & 1U));
    }
}

static void hitag2_enc_build_frame(
    uint8_t frame[HITAG2_ENC_FRAME_BYTES],
    uint32_t uid,
    uint8_t button,
    uint16_t lctr,
    uint32_t ks) {
    memset(frame, 0, HITAG2_ENC_FRAME_BYTES);
    hitag2_enc_put_field(frame, 0U, 0x0001U, 16U); /* marker */
    hitag2_enc_put_field(frame, 16U, uid, 32U);
    hitag2_enc_put_field(frame, 48U, (uint32_t)(button & 0x0FU), 4U);
    hitag2_enc_put_field(frame, 52U, (uint32_t)(lctr & 0x3FFU), 10U);
    hitag2_enc_put_field(frame, 62U, ks, 32U);
    hitag2_enc_set_bit(frame, 94U, 0U);
    /* checksum: XOR of 10 bytes over bits [15..95) -> chk at bits [95..103) */
    uint8_t chk = 0U;
    for(uint8_t k = 0U; k < 10U; k++) {
        uint8_t byte = 0U;
        for(uint8_t b = 0U; b < 8U; b++) {
            byte = (uint8_t)((byte << 1U) | hitag2_enc_get_bit(frame, 15U + 8U * k + b));
        }
        chk ^= byte;
    }
    hitag2_enc_put_field(frame, 95U, chk, 8U);
}

/* ------------------------------------------------------------------ */
/* Manchester (G.E. Thomas) upload: each bit -> half-bits [!v, v],    */
/* run-length-encoded into te_short / te_long pulses. The decoder      */
/* estimates te per burst and tries both polarities.                   */
/* ------------------------------------------------------------------ */

static bool hitag2_enc_build_upload(struct SubGhzProtocolEncoderHitag2* instance) {
    LevelDuration* upload = instance->encoder.upload;
    if(!upload) return false;

    uint8_t halfbits[(HITAG2_ENC_PREAMBLE_BITS + HITAG2_ENC_DATA_BITS) * 2U];
    size_t nhb = 0U;

    /* preamble: run of '1' bits for carrier/te sync */
    for(uint8_t i = 0U; i < HITAG2_ENC_PREAMBLE_BITS; i++) {
        halfbits[nhb++] = 0U;
        halfbits[nhb++] = 1U;
    }
    /* frame bits */
    for(uint32_t i = 0U; i < HITAG2_ENC_DATA_BITS; i++) {
        uint8_t v = hitag2_enc_get_bit(instance->frame, i);
        halfbits[nhb++] = (uint8_t)(v ^ 1U);
        halfbits[nhb++] = v;
    }

    size_t index = 0U;
    size_t i = 0U;
    while(i < nhb && index < HITAG2_ENC_UPLOAD_CAPACITY - 1U) {
        size_t run = 1U;
        while(i + run < nhb && halfbits[i + run] == halfbits[i]) run++;
        upload[index++] =
            level_duration_make(halfbits[i] != 0U, (uint32_t)(run * HITAG2_ENC_TE_SHORT));
        i += run;
    }
    upload[index++] = level_duration_make(false, HITAG2_ENC_GAP_US);

    instance->encoder.size_upload = index;
    instance->encoder.front = 0U;
    return true;
}

/* vendored from lib/subghz/protocols/common.c (not exported) */
void subghz_protocol_encoder_common_free(void* context) {
    furi_assert(context);
    SubGhzProtocolEncoderCommon* instance = context;
    free(instance->encoder.upload);
    free(instance);
}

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

static void* hitag2_enc_alloc(SubGhzEnvironment* environment) {
    UNUSED(environment);
    struct SubGhzProtocolEncoderHitag2* instance =
        calloc(1, sizeof(struct SubGhzProtocolEncoderHitag2));
    furi_check(instance);
    instance->base.protocol = &subghz_protocol_hitag2;
    instance->generic.protocol_name = instance->base.protocol->name;
    instance->encoder.repeat = HITAG2_ENC_DEFAULT_REPEAT;
    return instance;
}

static void hitag2_enc_stop(void* context) {
    furi_assert(context);
    struct SubGhzProtocolEncoderHitag2* instance = context;
    instance->encoder.is_running = false;
    instance->encoder.front = 0;
}

static SubGhzProtocolStatus hitag2_enc_deserialize(void* context, FlipperFormat* flipper_format) {
    furi_check(context);
    furi_check(flipper_format);
    struct SubGhzProtocolEncoderHitag2* instance = context;

    instance->encoder.is_running = false;
    instance->encoder.front = 0U;

    /* protocol name must match */
    flipper_format_rewind(flipper_format);
    FuriString* protocol_name = furi_string_alloc();
    bool protocol_ok = flipper_format_read_string(flipper_format, "Protocol", protocol_name) &&
                       furi_string_equal(protocol_name, instance->base.protocol->name);
    furi_string_free(protocol_name);
    if(!protocol_ok) return SubGhzProtocolStatusErrorParserOthers;

    /* generic Key blob (uid|btn|lctr|ks_hi) + Bit */
    SubGhzProtocolStatus ret = subghz_block_generic_deserialize_check_count_bit(
        &instance->generic, flipper_format, subghz_protocol_hitag2_enc_const.min_count_bit_for_found);
    if(ret != SubGhzProtocolStatusOk) return ret;

    instance->uid = (uint32_t)(instance->generic.data >> 32U);
    instance->button = (uint8_t)((instance->generic.data >> 28U) & 0x0FU);
    instance->lctr = (uint16_t)((instance->generic.data >> 18U) & 0x3FFU);
    if(instance->uid == 0U || instance->uid == 0xFFFFFFFFU) {
        return SubGhzProtocolStatusErrorParserOthers;
    }

    /* full stored keystream (replay fallback) */
    uint32_t ks_stored = 0U;
    flipper_format_rewind(flipper_format);
    flipper_format_read_uint32(flipper_format, HITAG2_KS_FIELD, &ks_stored, 1);
    instance->ks = ks_stored;

    /* key + epoch: prefer explicit .sub fields (hell write-back), else key DB by UID */
    instance->have_key = false;
    instance->epoch = 0U;
    flipper_format_rewind(flipper_format);
    if(flipper_format_read_hex(flipper_format, HITAG2_KEY_FIELD, instance->key, 6U)) {
        instance->have_key = true;
        uint32_t epoch = 0U;
        flipper_format_rewind(flipper_format);
        if(flipper_format_read_uint32(flipper_format, HITAG2_EPOCH_FIELD, &epoch, 1)) {
            instance->epoch = epoch & 0x3FFFFUL;
        }
    } else {
        Hitag2KeyDbRecord rec;
        if(hitag2_key_db_find(instance->uid, &rec) && rec.has_key) {
            memcpy(instance->key, rec.key, 6);
            instance->epoch = rec.epoch & 0x3FFFFUL;
            instance->have_key = true;
        }
    }

    uint16_t control = instance->lctr & 0x3FFU;
    uint8_t button = instance->button & 0x0FU;

    if(instance->have_key) {
        /* optional D-pad / global button override (OK keeps the captured button) */
        if(subghz_custom_btn_get_original() == 0) {
            subghz_custom_btn_set_original(button);
        }
        subghz_custom_btn_set_max(4);
        uint8_t override_btn = 0U;
        if(subghz_block_generic_global_button_override_get(&override_btn)) {
            button = override_btn & 0x0FU;
        }

        /* advance the 28-bit rolling counter (epoch:18 | control:10) */
        uint32_t txraw = 0U;
        flipper_format_rewind(flipper_format);
        flipper_format_read_uint32(flipper_format, "TxRaw", &txraw, 1);
        uint32_t override_cnt = 0U;
        uint32_t counter28 = ((instance->epoch & 0x3FFFFUL) << 10U) | (control & 0x3FFU);
        if(subghz_block_generic_global_counter_override_get(&override_cnt)) {
            counter28 = override_cnt & 0x0FFFFFFFUL;
        } else if(txraw == 0U) {
            uint32_t step = (uint32_t)furi_hal_subghz_get_rolling_counter_mult();
            if(step == 0U) step = 1U;
            counter28 = (counter28 + step) & 0x0FFFFFFFUL;
        }
        control = (uint16_t)(counter28 & 0x3FFU);
        instance->epoch = (counter28 >> 10U) & 0x3FFFFUL;

        instance->ks = hitag2_enc_generate_authenticator(
            instance->uid, button, control, instance->key, instance->epoch);
    }

    instance->button = button;
    instance->lctr = control;
    hitag2_enc_build_frame(instance->frame, instance->uid, button, control, instance->ks);

    /* keep generic + persist advanced state so the next hold re-arms climbed */
    instance->generic.serial = instance->uid;
    instance->generic.btn = button;
    instance->generic.cnt = control;
    instance->generic.data = ((uint64_t)instance->uid << 32U) |
                             ((uint64_t)(button & 0x0FU) << 28U) |
                             ((uint64_t)(control & 0x3FFU) << 18U) |
                             (uint64_t)(instance->ks >> 14U);
    instance->generic.data_count_bit = HITAG2_ENC_DATA_BITS;

    if(instance->have_key) {
        uint8_t key_data[sizeof(uint64_t)];
        for(size_t i = 0; i < sizeof(uint64_t); i++) {
            key_data[sizeof(uint64_t) - 1 - i] =
                (uint8_t)((instance->generic.data >> (i * 8)) & 0xFF);
        }
        flipper_format_rewind(flipper_format);
        flipper_format_update_hex(flipper_format, "Key", key_data, sizeof(uint64_t));
        flipper_format_rewind(flipper_format);
        flipper_format_insert_or_update_uint32(flipper_format, HITAG2_KS_FIELD, &instance->ks, 1);
        uint32_t cnt_store = control;
        flipper_format_rewind(flipper_format);
        flipper_format_insert_or_update_uint32(flipper_format, "Cnt", &cnt_store, 1);
        uint32_t epoch_store = instance->epoch;
        flipper_format_rewind(flipper_format);
        flipper_format_insert_or_update_uint32(flipper_format, HITAG2_EPOCH_FIELD, &epoch_store, 1);
    }

    uint32_t repeat = HITAG2_ENC_DEFAULT_REPEAT;
    flipper_format_rewind(flipper_format);
    flipper_format_read_uint32(flipper_format, "Repeat", &repeat, 1);
    instance->encoder.repeat = (repeat == 0U) ? HITAG2_ENC_DEFAULT_REPEAT : (size_t)repeat;

    free(instance->encoder.upload);
    instance->encoder.upload = malloc(HITAG2_ENC_UPLOAD_CAPACITY * sizeof(LevelDuration));
    furi_check(instance->encoder.upload);
    if(!hitag2_enc_build_upload(instance)) return SubGhzProtocolStatusErrorParserOthers;
    instance->encoder.is_running = true;

    FURI_LOG_I(
        TAG,
        "TX UID:%08lX Btn:%X Cnt:%03X Ks:%08lX Epoch:%05lX key:%d",
        (unsigned long)instance->uid,
        button,
        control,
        (unsigned long)instance->ks,
        (unsigned long)instance->epoch,
        instance->have_key);

    return SubGhzProtocolStatusOk;
}

static const SubGhzProtocolEncoder enc_hitag2_vt = {
    .alloc = hitag2_enc_alloc,
    .free = subghz_protocol_encoder_common_free,
    .deserialize = hitag2_enc_deserialize,
    .stop = hitag2_enc_stop,
    .yield = subghz_protocol_encoder_common_yield,
};

/* Plugin-local protocol object: encoder alloc points base.protocol here. */
const SubGhzProtocol subghz_protocol_hitag2 = {
    .name = SUBGHZ_PROTOCOL_HITAG2_NAME,
    .type = SubGhzProtocolTypeDynamic,
    .flag = SubGhzProtocolFlag_433 | SubGhzProtocolFlag_AM | SubGhzProtocolFlag_Decodable |
            SubGhzProtocolFlag_Load | SubGhzProtocolFlag_Save | SubGhzProtocolFlag_Send,
    .decoder = NULL,
    .encoder = &enc_hitag2_vt,
};

static const SubGhzEncodePluginEntry enc_hitag2_entry = {
    .name = SUBGHZ_PROTOCOL_HITAG2_NAME,
    .encoder = &enc_hitag2_vt};
static const FlipperAppPluginDescriptor enc_hitag2_descriptor = {
    .appid = SUBGHZ_ENCODE_PLUGIN_APP_ID,
    .ep_api_version = SUBGHZ_ENCODE_PLUGIN_API_VERSION,
    .entry_point = &enc_hitag2_entry};
const FlipperAppPluginDescriptor* enc_hitag2_ep(void) {
    return &enc_hitag2_descriptor;
}
