#include "microchip_hcs361.h"

#include "common.h"
#include "keeloq_common.h"

#include "../subghz_keystore.h"
#include "../subghz_keystore_i.h"

#include "../blocks/const.h"
#include "../blocks/decoder.h"
#include "../blocks/encoder.h"
#include "../blocks/generic.h"
#include "../blocks/math.h"
#include "../blocks/custom_btn_i.h"

#define TAG "SubGhzProtocolMicrochipHCS361"

/* 67-bit frame: hop32 | serial28 | btn4 | VLOW | CRC2. */
#define HCS361_FRAME_BITS  67u
#define HCS361_FRAME_BYTES 9u

/* No-Sync 833 bit/s timing (the rtl_433_tests Jeep remotes); 315 MHz, OOK/PWM.
 * PWM: bit 1 = short high + long low, bit 0 = long high + short low. */
static const SubGhzBlockConst subghz_protocol_microchip_hcs361_const = {
    .te_short = 400,
    .te_long = 800,
    .te_delta = 140,
    .min_count_bit_for_found = HCS361_FRAME_BITS,
};

struct SubGhzProtocolDecoderMicrochipHcs361 {
    SubGhzProtocolDecoderBase base;

    SubGhzBlockDecoder decoder;
    SubGhzBlockGeneric generic;

    SubGhzKeystore* keystore;
    const char* manufacture_name;
    FuriString* manufacture_from_file;

    uint16_t header_count;
    uint8_t data_bytes[HCS361_FRAME_BYTES];
    uint8_t vlow;
};

struct SubGhzProtocolEncoderMicrochipHcs361 {
    SubGhzProtocolEncoderBase base;

    SubGhzProtocolBlockEncoder encoder;
    SubGhzBlockGeneric generic;

    SubGhzKeystore* keystore;
    const char* manufacture_name;
    FuriString* manufacture_from_file;
    uint8_t vlow;
};

typedef enum {
    Hcs361DecoderStepReset = 0,
    Hcs361DecoderStepSaveDuration,
    Hcs361DecoderStepCheckDuration,
} Hcs361DecoderStep;

const SubGhzProtocolDecoder subghz_protocol_microchip_hcs361_decoder = {
    .alloc = subghz_protocol_decoder_microchip_hcs361_alloc,
    .free = subghz_protocol_decoder_microchip_hcs361_free,
    .feed = subghz_protocol_decoder_microchip_hcs361_feed,
    .reset = subghz_protocol_decoder_microchip_hcs361_reset,
    .get_hash_data = subghz_protocol_decoder_common_get_hash_data,
    .serialize = subghz_protocol_decoder_microchip_hcs361_serialize,
    .deserialize = subghz_protocol_decoder_microchip_hcs361_deserialize,
    .get_string = subghz_protocol_decoder_microchip_hcs361_get_string,
};

const SubGhzProtocolEncoder subghz_protocol_microchip_hcs361_encoder = {
    .alloc = subghz_protocol_encoder_microchip_hcs361_alloc,
    .free = subghz_protocol_encoder_microchip_hcs361_free,
    .deserialize = subghz_protocol_encoder_microchip_hcs361_deserialize,
    .stop = subghz_protocol_encoder_microchip_hcs361_stop,
    .yield = subghz_protocol_encoder_microchip_hcs361_yield,
};

const SubGhzProtocol subghz_protocol_microchip_hcs361 = {
    .name = SUBGHZ_PROTOCOL_MICROCHIP_HCS361_NAME,
    .type = SubGhzProtocolTypeDynamic,
    .flag = SubGhzProtocolFlag_315 | SubGhzProtocolFlag_AM | SubGhzProtocolFlag_Decodable |
            SubGhzProtocolFlag_Load | SubGhzProtocolFlag_Save | SubGhzProtocolFlag_Send,

    .decoder = &subghz_protocol_microchip_hcs361_decoder,
    .encoder = &subghz_protocol_microchip_hcs361_encoder,
};

/* ---------- bit / framing helpers (transmitted order, MSB-first per byte) ---------- */

static inline void hcs361_set_bit(uint8_t* b, size_t i, uint8_t v) {
    if(v)
        b[i / 8] |= (uint8_t)(0x80u >> (i % 8));
    else
        b[i / 8] &= (uint8_t)~(0x80u >> (i % 8));
}

static inline uint8_t hcs361_get_bit(const uint8_t* b, size_t i) {
    return (uint8_t)((b[i / 8] >> (7 - (i % 8))) & 1u);
}

/* datasheet 2-bit CRC over the first 65 bits; returns value 0..3 (emitted (crc>>1),(crc&1)). */
static uint8_t hcs361_crc(const uint8_t* b) {
    int crc = 0;
    for(size_t i = 0; i < 65; i++) {
        int bit = hcs361_get_bit(b, i);
        int crc_bit = ((crc >> 1) ^ bit) & 1;
        crc = crc_bit | (((crc_bit ^ crc) << 1) & 2);
    }
    return (uint8_t)crc;
}

/* plaintext packing shared by encode and decode-check. */
static inline uint32_t hcs361_plain(uint8_t btn, uint32_t serial, uint16_t cnt) {
    return ((uint32_t)btn << 28) | ((serial & 0x3FFu) << 16) | cnt;
}

/* Build the 9-byte frame from fields; computes the KeeLoq hop via the reused engine. */
static void hcs361_pack(
    uint8_t* b,
    uint32_t hop,
    uint32_t fix,
    uint8_t vlow) {
    memset(b, 0, HCS361_FRAME_BYTES);
    for(size_t i = 0; i < 32; i++) hcs361_set_bit(b, i, (hop >> i) & 1u);
    for(size_t i = 0; i < 32; i++) hcs361_set_bit(b, 32 + i, (fix >> i) & 1u);
    hcs361_set_bit(b, 64, vlow & 1u);
    uint8_t crc = hcs361_crc(b);
    hcs361_set_bit(b, 65, (crc >> 1) & 1u);
    hcs361_set_bit(b, 66, crc & 1u);
}

/* ---------- KeeLoq keystore walk (REUSES keeloq_common.c, no crypto here) ---------- */

static bool hcs361_keeloq_solve(
    SubGhzKeystore* keystore,
    uint32_t fix,
    uint32_t hop,
    uint8_t btn,
    uint32_t serial,
    uint16_t* out_cnt,
    const char** out_name) {
    SUBGHZ_KEYSTORE_FOR_EACH(mc, keystore) {
        uint64_t man = 0;
        uint32_t decrypt = 0;
        bool have = true;
        switch(mc->type) {
        case KEELOQ_LEARNING_SIMPLE:
            decrypt = subghz_protocol_keeloq_common_decrypt(hop, mc->key);
            break;
        case KEELOQ_LEARNING_NORMAL:
            man = subghz_protocol_keeloq_common_normal_learning(fix, mc->key);
            decrypt = subghz_protocol_keeloq_common_decrypt(hop, man);
            break;
        case KEELOQ_LEARNING_SECURE:
            man = subghz_protocol_keeloq_common_secure_learning(fix, 0, mc->key);
            decrypt = subghz_protocol_keeloq_common_decrypt(hop, man);
            break;
        case KEELOQ_LEARNING_MAGIC_XOR_TYPE_1:
            man = subghz_protocol_keeloq_common_magic_xor_type1_learning(fix, mc->key);
            decrypt = subghz_protocol_keeloq_common_decrypt(hop, man);
            break;
        case KEELOQ_LEARNING_MAGIC_SERIAL_TYPE_1:
            man = subghz_protocol_keeloq_common_magic_serial_type1_learning(fix, mc->key);
            decrypt = subghz_protocol_keeloq_common_decrypt(hop, man);
            break;
        case KEELOQ_LEARNING_MAGIC_SERIAL_TYPE_2:
            man = subghz_protocol_keeloq_common_magic_serial_type2_learning(fix, mc->key);
            decrypt = subghz_protocol_keeloq_common_decrypt(hop, man);
            break;
        case KEELOQ_LEARNING_MAGIC_SERIAL_TYPE_3:
            man = subghz_protocol_keeloq_common_magic_serial_type3_learning(fix, mc->key);
            decrypt = subghz_protocol_keeloq_common_decrypt(hop, man);
            break;
        default:
            have = false;
            break;
        }
        if(have && ((decrypt >> 28) == btn) &&
           (((decrypt >> 16) & 0x3FFu) == (serial & 0x3FFu))) {
            *out_cnt = (uint16_t)(decrypt & 0xFFFFu);
            *out_name = subghz_keystore_keep_name(keystore, furi_string_get_cstr(mc->name));
            return true;
        }
    }
    return false;
}

/* ---------- decoder ---------- */

void* subghz_protocol_decoder_microchip_hcs361_alloc(SubGhzEnvironment* environment) {
    SubGhzProtocolDecoderMicrochipHcs361* instance =
        malloc(sizeof(SubGhzProtocolDecoderMicrochipHcs361));
    furi_check(instance);
    memset(instance, 0, sizeof(*instance));
    instance->base.protocol = &subghz_protocol_microchip_hcs361;
    instance->generic.protocol_name = instance->base.protocol->name;
    instance->keystore = subghz_environment_get_keystore(environment);
    instance->manufacture_from_file = furi_string_alloc();
    instance->manufacture_name = "";
    return instance;
}

void subghz_protocol_decoder_microchip_hcs361_free(void* context) {
    furi_assert(context);
    SubGhzProtocolDecoderMicrochipHcs361* instance = context;
    furi_string_free(instance->manufacture_from_file);
    free(instance);
}

void subghz_protocol_decoder_microchip_hcs361_reset(void* context) {
    furi_assert(context);
    SubGhzProtocolDecoderMicrochipHcs361* instance = context;
    instance->decoder.parser_step = Hcs361DecoderStepReset;
    instance->decoder.decode_count_bit = 0;
    instance->header_count = 0;
    memset(instance->data_bytes, 0, HCS361_FRAME_BYTES);
}

/* On a complete 67-bit frame: validate, recover fields, walk the keystore. */
static void hcs361_on_frame(SubGhzProtocolDecoderMicrochipHcs361* instance) {
    const uint8_t* b = instance->data_bytes;

    /* DECODE_FAIL_SANITY: data all 0xFF */
    bool all_ff = true;
    for(int i = 0; i < 8; i++)
        if(b[i] != 0xFF) all_ff = false;
    if(all_ff) return;

    uint8_t actual_crc = (uint8_t)((hcs361_get_bit(b, 65) << 1) | hcs361_get_bit(b, 66));
    if(actual_crc != hcs361_crc(b)) return; /* DECODE_FAIL_MIC */

    uint32_t hop = 0, fix = 0;
    for(size_t i = 0; i < 32; i++) hop |= ((uint32_t)hcs361_get_bit(b, i)) << i;
    for(size_t i = 0; i < 32; i++) fix |= ((uint32_t)hcs361_get_bit(b, 32 + i)) << i;

    uint32_t serial = fix & 0x0FFFFFFFu;
    uint8_t btn = (uint8_t)(fix >> 28);
    if(serial == 0) return; /* DECODE_FAIL_SANITY: serial all 0 */

    instance->generic.serial = serial;
    instance->generic.btn = btn;
    instance->vlow = hcs361_get_bit(b, 64);
    instance->generic.data = (uint64_t)fix << 32 | hop;
    instance->generic.data_count_bit = HCS361_FRAME_BITS;

    uint16_t cnt = 0;
    const char* name = "Unknown";
    if(hcs361_keeloq_solve(instance->keystore, fix, hop, btn, serial, &cnt, &name)) {
        instance->generic.cnt = cnt;
        instance->manufacture_name = name;
    } else {
        instance->generic.cnt = 0;
        instance->manufacture_name = "Unknown";
    }

    if(!subghz_custom_btn_has_original()) subghz_custom_btn_set_original(btn);
    subghz_custom_btn_set_max(4);

    if(instance->base.callback)
        instance->base.callback(&instance->base, instance->base.context);
}

void subghz_protocol_decoder_microchip_hcs361_feed(void* context, bool level, uint32_t duration) {
    furi_assert(context);
    SubGhzProtocolDecoderMicrochipHcs361* instance = context;
    const SubGhzBlockConst* c = &subghz_protocol_microchip_hcs361_const;

    switch(instance->decoder.parser_step) {
    case Hcs361DecoderStepReset:
        /* Wait for the long header gap (>= ~8 TE low) that precedes the data. */
        if(!level && (duration >= (uint32_t)c->te_short * 8)) {
            instance->decoder.parser_step = Hcs361DecoderStepSaveDuration;
            instance->decoder.decode_count_bit = 0;
            memset(instance->data_bytes, 0, HCS361_FRAME_BYTES);
        }
        break;
    case Hcs361DecoderStepSaveDuration:
        if(level) {
            instance->decoder.te_last = duration;
            instance->decoder.parser_step = Hcs361DecoderStepCheckDuration;
        }
        break;
    case Hcs361DecoderStepCheckDuration:
        if(!level) {
            /* End of burst (long silence): evaluate frame. */
            if(duration >= (uint32_t)c->te_long * 3) {
                if(instance->decoder.decode_count_bit == HCS361_FRAME_BITS) {
                    hcs361_on_frame(instance);
                }
                instance->decoder.parser_step = Hcs361DecoderStepReset;
                instance->decoder.decode_count_bit = 0;
                break;
            }
            uint8_t bit;
            if((DURATION_DIFF(instance->decoder.te_last, c->te_short) < c->te_delta) &&
               (DURATION_DIFF(duration, c->te_long) < c->te_delta * 2)) {
                bit = 1; /* short high + long low */
            } else if(
                (DURATION_DIFF(instance->decoder.te_last, c->te_long) < c->te_delta * 2) &&
                (DURATION_DIFF(duration, c->te_short) < c->te_delta)) {
                bit = 0; /* long high + short low */
            } else {
                instance->decoder.parser_step = Hcs361DecoderStepReset;
                break;
            }
            if(instance->decoder.decode_count_bit < HCS361_FRAME_BITS) {
                hcs361_set_bit(
                    instance->data_bytes, instance->decoder.decode_count_bit, bit);
                instance->decoder.decode_count_bit++;
            }
            instance->decoder.parser_step = Hcs361DecoderStepSaveDuration;
        } else {
            instance->decoder.parser_step = Hcs361DecoderStepReset;
        }
        break;
    }
}

SubGhzProtocolStatus subghz_protocol_decoder_microchip_hcs361_serialize(
    void* context,
    FlipperFormat* flipper_format,
    SubGhzRadioPreset* preset) {
    furi_assert(context);
    SubGhzProtocolDecoderMicrochipHcs361* instance = context;
    SubGhzProtocolStatus res =
        subghz_block_generic_serialize(&instance->generic, flipper_format, preset);
    if((res == SubGhzProtocolStatusOk) && instance->manufacture_name &&
       !flipper_format_write_string_cstr(
           flipper_format, "Manufacture", instance->manufacture_name)) {
        res = SubGhzProtocolStatusError;
    }
    return res;
}

SubGhzProtocolStatus subghz_protocol_decoder_microchip_hcs361_deserialize(
    void* context,
    FlipperFormat* flipper_format) {
    furi_assert(context);
    SubGhzProtocolDecoderMicrochipHcs361* instance = context;
    SubGhzProtocolStatus res = subghz_block_generic_deserialize_check_count_bit(
        &instance->generic, flipper_format, HCS361_FRAME_BITS);
    if(res != SubGhzProtocolStatusOk) return res;
    if(flipper_format_read_string(
           flipper_format, "Manufacture", instance->manufacture_from_file)) {
        instance->manufacture_name = furi_string_get_cstr(instance->manufacture_from_file);
    }
    return SubGhzProtocolStatusOk;
}

void subghz_protocol_decoder_microchip_hcs361_get_string(void* context, FuriString* output) {
    furi_assert(context);
    SubGhzProtocolDecoderMicrochipHcs361* instance = context;
    uint32_t fix = (uint32_t)(instance->generic.data >> 32);
    uint32_t hop = (uint32_t)(instance->generic.data & 0xFFFFFFFF);

    /* Preview the pressed D-pad button so the Btn line tracks the code the encoder
     * would send: Up=0x1 Btn1, Down=0x2 Btn2, Left=0x4 Btn3, Right=0x8 Btn4. */
    uint8_t display_btn = instance->generic.btn;
    switch(subghz_custom_btn_get()) {
    case SUBGHZ_CUSTOM_BTN_UP:
        display_btn = 0x1;
        break;
    case SUBGHZ_CUSTOM_BTN_DOWN:
        display_btn = 0x2;
        break;
    case SUBGHZ_CUSTOM_BTN_LEFT:
        display_btn = 0x4;
        break;
    case SUBGHZ_CUSTOM_BTN_RIGHT:
        display_btn = 0x8;
        break;
    default:
        break;
    }

    furi_string_printf(
        output,
        "%s [KeeLoq (%s)]\r\n"
        "Fix:%08lX Hop:%08lX\r\n"
        "Sn:%07lX Btn:%X Cnt:%04lX VLOW:%u\r\n",
        SUBGHZ_PROTOCOL_MICROCHIP_HCS361_NAME,
        instance->manufacture_name ? instance->manufacture_name : "Unknown",
        (unsigned long)fix,
        (unsigned long)hop,
        (unsigned long)instance->generic.serial,
        display_btn,
        (unsigned long)instance->generic.cnt,
        instance->vlow);
}

/* ---------- encoder ---------- */

void* subghz_protocol_encoder_microchip_hcs361_alloc(SubGhzEnvironment* environment) {
    SubGhzProtocolEncoderMicrochipHcs361* instance =
        malloc(sizeof(SubGhzProtocolEncoderMicrochipHcs361));
    furi_check(instance);
    memset(instance, 0, sizeof(*instance));
    instance->base.protocol = &subghz_protocol_microchip_hcs361;
    instance->generic.protocol_name = instance->base.protocol->name;
    instance->keystore = subghz_environment_get_keystore(environment);
    instance->manufacture_from_file = furi_string_alloc();
    instance->manufacture_name = "";
    instance->encoder.repeat = 10;
    instance->encoder.size_upload = 512;
    instance->encoder.upload = malloc(instance->encoder.size_upload * sizeof(LevelDuration));
    furi_check(instance->encoder.upload);
    instance->encoder.is_running = false;
    return instance;
}

void subghz_protocol_encoder_microchip_hcs361_free(void* context) {
    furi_assert(context);
    SubGhzProtocolEncoderMicrochipHcs361* instance = context;
    furi_string_free(instance->manufacture_from_file);
    free(instance->encoder.upload);
    free(instance);
}

/* Derive the KeeLoq hop for the chosen manufacturer and (cnt+1). Returns hop, 0 on no key. */
static uint32_t hcs361_encode_hop(
    SubGhzKeystore* keystore,
    const char* manufacture_name,
    uint32_t serial,
    uint8_t btn,
    uint16_t cnt) {
    uint32_t fix = ((uint32_t)btn << 28) | (serial & 0x0FFFFFFFu);
    uint32_t plain = hcs361_plain(btn, serial, (uint16_t)(cnt + 1));
    SUBGHZ_KEYSTORE_FOR_EACH(mc, keystore) {
        if(strcmp(furi_string_get_cstr(mc->name), manufacture_name) != 0) continue;
        uint64_t man = 0;
        switch(mc->type) {
        case KEELOQ_LEARNING_SIMPLE:
            return subghz_protocol_keeloq_common_encrypt(plain, mc->key);
        case KEELOQ_LEARNING_NORMAL:
            man = subghz_protocol_keeloq_common_normal_learning(fix, mc->key);
            return subghz_protocol_keeloq_common_encrypt(plain, man);
        case KEELOQ_LEARNING_SECURE:
            man = subghz_protocol_keeloq_common_secure_learning(fix, 0, mc->key);
            return subghz_protocol_keeloq_common_encrypt(plain, man);
        case KEELOQ_LEARNING_MAGIC_XOR_TYPE_1:
            man = subghz_protocol_keeloq_common_magic_xor_type1_learning(fix, mc->key);
            return subghz_protocol_keeloq_common_encrypt(plain, man);
        case KEELOQ_LEARNING_MAGIC_SERIAL_TYPE_1:
            man = subghz_protocol_keeloq_common_magic_serial_type1_learning(fix, mc->key);
            return subghz_protocol_keeloq_common_encrypt(plain, man);
        case KEELOQ_LEARNING_MAGIC_SERIAL_TYPE_2:
            man = subghz_protocol_keeloq_common_magic_serial_type2_learning(fix, mc->key);
            return subghz_protocol_keeloq_common_encrypt(plain, man);
        case KEELOQ_LEARNING_MAGIC_SERIAL_TYPE_3:
            man = subghz_protocol_keeloq_common_magic_serial_type3_learning(fix, mc->key);
            return subghz_protocol_keeloq_common_encrypt(plain, man);
        default:
            break;
        }
    }
    return 0;
}

/* Multi-button: Valkyrie's map_get is a no-op, so map the custom-button id directly. */
static uint8_t hcs361_button(uint8_t original) {
    uint8_t btn = original;
    switch(subghz_custom_btn_get()) {
    case SUBGHZ_CUSTOM_BTN_UP:
        btn = 0x1;
        break;
    case SUBGHZ_CUSTOM_BTN_DOWN:
        btn = 0x2;
        break;
    case SUBGHZ_CUSTOM_BTN_LEFT:
        btn = 0x4;
        break;
    case SUBGHZ_CUSTOM_BTN_RIGHT:
        btn = 0x8;
        break;
    default:
        break;
    }
    return btn;
}

/* Fill the PWM upload for the current generic fields. Returns number of items. */
static size_t hcs361_build_upload(SubGhzProtocolEncoderMicrochipHcs361* instance) {
    const SubGhzBlockConst* c = &subghz_protocol_microchip_hcs361_const;
    uint8_t btn = hcs361_button(instance->generic.btn);
    uint32_t fix = ((uint32_t)btn << 28) | (instance->generic.serial & 0x0FFFFFFFu);
    uint32_t hop = hcs361_encode_hop(
        instance->keystore,
        instance->manufacture_name,
        instance->generic.serial,
        btn,
        (uint16_t)instance->generic.cnt);

    uint8_t frame[HCS361_FRAME_BYTES];
    hcs361_pack(frame, hop, fix, instance->vlow);
    /* bump stored counter so the next TX rolls forward */
    instance->generic.cnt = (uint16_t)(instance->generic.cnt + 1);

    size_t n = 0;
    LevelDuration* up = instance->encoder.upload;
    /* preamble: 12 short pulses (high/low TE) */
    for(int i = 0; i < 12 && n + 2 < instance->encoder.size_upload; i++) {
        up[n++] = level_duration_make(true, c->te_short);
        up[n++] = level_duration_make(false, c->te_short);
    }
    /* header gap */
    up[n++] = level_duration_make(false, c->te_short * 10);
    /* data bits */
    for(size_t i = 0; i < HCS361_FRAME_BITS && n + 2 < instance->encoder.size_upload; i++) {
        if(hcs361_get_bit(frame, i)) {
            up[n++] = level_duration_make(true, c->te_short);
            up[n++] = level_duration_make(false, c->te_long);
        } else {
            up[n++] = level_duration_make(true, c->te_long);
            up[n++] = level_duration_make(false, c->te_short);
        }
    }
    /* inter-frame silence */
    up[n++] = level_duration_make(false, c->te_short * 20);
    return n;
}

bool subghz_protocol_microchip_hcs361_create_data(
    void* context,
    FlipperFormat* flipper_format,
    uint32_t serial,
    uint8_t btn,
    uint16_t cnt,
    const char* manufacture_name,
    SubGhzRadioPreset* preset) {
    furi_assert(context);
    SubGhzProtocolEncoderMicrochipHcs361* instance = context;
    instance->generic.serial = serial;
    instance->generic.btn = btn;
    instance->generic.cnt = cnt;
    instance->manufacture_name = manufacture_name;
    instance->generic.data_count_bit = HCS361_FRAME_BITS;

    uint32_t fix = ((uint32_t)btn << 28) | (serial & 0x0FFFFFFFu);
    uint32_t hop = hcs361_encode_hop(instance->keystore, manufacture_name, serial, btn, cnt);
    instance->generic.data = (uint64_t)fix << 32 | hop;

    SubGhzProtocolStatus res =
        subghz_block_generic_serialize(&instance->generic, flipper_format, preset);
    if((res == SubGhzProtocolStatusOk) && manufacture_name) {
        flipper_format_write_string_cstr(flipper_format, "Manufacture", manufacture_name);
    }
    return res == SubGhzProtocolStatusOk;
}

SubGhzProtocolStatus subghz_protocol_encoder_microchip_hcs361_deserialize(
    void* context,
    FlipperFormat* flipper_format) {
    furi_assert(context);
    SubGhzProtocolEncoderMicrochipHcs361* instance = context;
    SubGhzProtocolStatus res = subghz_block_generic_deserialize_check_count_bit(
        &instance->generic, flipper_format, HCS361_FRAME_BITS);
    if(res != SubGhzProtocolStatusOk) return res;
    if(flipper_format_read_string(
           flipper_format, "Manufacture", instance->manufacture_from_file)) {
        instance->manufacture_name = furi_string_get_cstr(instance->manufacture_from_file);
    }
    if(!subghz_custom_btn_has_original())
        subghz_custom_btn_set_original(instance->generic.btn);
    subghz_custom_btn_set_max(4);

    instance->encoder.size_upload = hcs361_build_upload(instance);
    instance->encoder.front = 0;
    instance->encoder.is_running = true;
    return SubGhzProtocolStatusOk;
}

void subghz_protocol_encoder_microchip_hcs361_stop(void* context) {
    furi_assert(context);
    SubGhzProtocolEncoderMicrochipHcs361* instance = context;
    instance->encoder.is_running = false;
}

LevelDuration subghz_protocol_encoder_microchip_hcs361_yield(void* context) {
    SubGhzProtocolEncoderMicrochipHcs361* instance = context;
    if(instance->encoder.repeat == 0 || !instance->encoder.is_running) {
        instance->encoder.is_running = false;
        return level_duration_reset();
    }
    LevelDuration ret = instance->encoder.upload[instance->encoder.front];
    if(++instance->encoder.front == instance->encoder.size_upload) {
        instance->encoder.repeat--;
        instance->encoder.front = 0;
    }
    return ret;
}
