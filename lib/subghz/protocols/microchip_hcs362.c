#include "microchip_hcs362.h"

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

#define TAG "SubGhzProtocolMicrochipHCS362"

/* 69-bit frame: hop32 | serial28 | btn4 | VLOW | CRC0 CRC1 | QUEUE0 QUEUE1. */
#define HCS362_FRAME_BITS  69u
#define HCS362_FRAME_BYTES 9u

/* PWM r_device timing (OOK, short=200/long=400). KAT runs PWM or G.E.Thomas MC;
 * the encoder emits PWM, which both the chip and this decoder accept. */
static const SubGhzBlockConst subghz_protocol_microchip_hcs362_const = {
    .te_short = 200,
    .te_long = 400,
    .te_delta = 90,
    .min_count_bit_for_found = HCS362_FRAME_BITS,
};

struct SubGhzProtocolDecoderMicrochipHcs362 {
    SubGhzProtocolDecoderBase base;

    SubGhzBlockDecoder decoder;
    SubGhzBlockGeneric generic;

    SubGhzKeystore* keystore;
    const char* manufacture_name;
    FuriString* manufacture_from_file;

    uint8_t data_bytes[HCS362_FRAME_BYTES];
    uint8_t vlow;
    uint8_t queue;
};

struct SubGhzProtocolEncoderMicrochipHcs362 {
    SubGhzProtocolEncoderBase base;

    SubGhzProtocolBlockEncoder encoder;
    SubGhzBlockGeneric generic;

    SubGhzKeystore* keystore;
    const char* manufacture_name;
    FuriString* manufacture_from_file;
    uint8_t vlow;
    uint8_t queue;
};

typedef enum {
    Hcs362DecoderStepReset = 0,
    Hcs362DecoderStepSaveDuration,
    Hcs362DecoderStepCheckDuration,
} Hcs362DecoderStep;

const SubGhzProtocolDecoder subghz_protocol_microchip_hcs362_decoder = {
    .alloc = subghz_protocol_decoder_microchip_hcs362_alloc,
    .free = subghz_protocol_decoder_microchip_hcs362_free,
    .feed = subghz_protocol_decoder_microchip_hcs362_feed,
    .reset = subghz_protocol_decoder_microchip_hcs362_reset,
    .get_hash_data = subghz_protocol_decoder_common_get_hash_data,
    .serialize = subghz_protocol_decoder_microchip_hcs362_serialize,
    .deserialize = subghz_protocol_decoder_microchip_hcs362_deserialize,
    .get_string = subghz_protocol_decoder_microchip_hcs362_get_string,
};

const SubGhzProtocolEncoder subghz_protocol_microchip_hcs362_encoder = {
    .alloc = subghz_protocol_encoder_microchip_hcs362_alloc,
    .free = subghz_protocol_encoder_microchip_hcs362_free,
    .deserialize = subghz_protocol_encoder_microchip_hcs362_deserialize,
    .stop = subghz_protocol_encoder_microchip_hcs362_stop,
    .yield = subghz_protocol_encoder_microchip_hcs362_yield,
};

const SubGhzProtocol subghz_protocol_microchip_hcs362 = {
    .name = SUBGHZ_PROTOCOL_MICROCHIP_HCS362_NAME,
    .type = SubGhzProtocolTypeDynamic,
    .flag = SubGhzProtocolFlag_315 | SubGhzProtocolFlag_433 | SubGhzProtocolFlag_AM |
            SubGhzProtocolFlag_Decodable | SubGhzProtocolFlag_Load | SubGhzProtocolFlag_Save |
            SubGhzProtocolFlag_Send,

    .decoder = &subghz_protocol_microchip_hcs362_decoder,
    .encoder = &subghz_protocol_microchip_hcs362_encoder,
};

/* ---------- bit / framing helpers (transmitted order, MSB-first per byte) ---------- */

static inline void hcs362_set_bit(uint8_t* b, size_t i, uint8_t v) {
    if(v)
        b[i / 8] |= (uint8_t)(0x80u >> (i % 8));
    else
        b[i / 8] &= (uint8_t)~(0x80u >> (i % 8));
}

static inline uint8_t hcs362_get_bit(const uint8_t* b, size_t i) {
    return (uint8_t)((b[i / 8] >> (7 - (i % 8))) & 1u);
}

/* hcs362_crc: datasheet Equation 3-1 over the first 65 bits; returns (crc1 << 1) | crc0. */
static uint8_t hcs362_crc(const uint8_t* b) {
    uint8_t crc0 = 0, crc1 = 0;
    for(size_t n = 0; n < 65; n++) {
        uint8_t d = hcs362_get_bit(b, n);
        uint8_t next_crc1 = crc0 ^ d;
        uint8_t next_crc0 = crc0 ^ d ^ crc1;
        crc0 = next_crc0;
        crc1 = next_crc1;
    }
    return (uint8_t)((crc1 << 1) | crc0);
}

static inline uint32_t hcs362_plain(uint8_t btn, uint32_t serial, uint16_t cnt) {
    return ((uint32_t)btn << 28) | ((serial & 0x3FFu) << 16) | cnt;
}

static void hcs362_pack(uint8_t* b, uint32_t hop, uint32_t fix, uint8_t vlow, uint8_t queue) {
    memset(b, 0, HCS362_FRAME_BYTES);
    for(size_t i = 0; i < 32; i++) hcs362_set_bit(b, i, (hop >> i) & 1u);
    for(size_t i = 0; i < 32; i++) hcs362_set_bit(b, 32 + i, (fix >> i) & 1u);
    hcs362_set_bit(b, 64, vlow & 1u);
    uint8_t crc = hcs362_crc(b);
    hcs362_set_bit(b, 65, crc & 1u); /* CRC0 */
    hcs362_set_bit(b, 66, (crc >> 1) & 1u); /* CRC1 */
    hcs362_set_bit(b, 67, queue & 1u); /* QUEUE0 */
    hcs362_set_bit(b, 68, (queue >> 1) & 1u); /* QUEUE1 */
}

/* ---------- KeeLoq keystore walk (REUSES keeloq_common.c, no crypto here) ---------- */

static bool hcs362_keeloq_solve(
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

void* subghz_protocol_decoder_microchip_hcs362_alloc(SubGhzEnvironment* environment) {
    SubGhzProtocolDecoderMicrochipHcs362* instance =
        malloc(sizeof(SubGhzProtocolDecoderMicrochipHcs362));
    furi_check(instance);
    memset(instance, 0, sizeof(*instance));
    instance->base.protocol = &subghz_protocol_microchip_hcs362;
    instance->generic.protocol_name = instance->base.protocol->name;
    instance->keystore = subghz_environment_get_keystore(environment);
    instance->manufacture_from_file = furi_string_alloc();
    instance->manufacture_name = "";
    return instance;
}

void subghz_protocol_decoder_microchip_hcs362_free(void* context) {
    furi_assert(context);
    SubGhzProtocolDecoderMicrochipHcs362* instance = context;
    furi_string_free(instance->manufacture_from_file);
    free(instance);
}

void subghz_protocol_decoder_microchip_hcs362_reset(void* context) {
    furi_assert(context);
    SubGhzProtocolDecoderMicrochipHcs362* instance = context;
    instance->decoder.parser_step = Hcs362DecoderStepReset;
    instance->decoder.decode_count_bit = 0;
    memset(instance->data_bytes, 0, HCS362_FRAME_BYTES);
}

static void hcs362_on_frame(SubGhzProtocolDecoderMicrochipHcs362* instance) {
    const uint8_t* b = instance->data_bytes;

    /* DECODE_FAIL_SANITY: bytes 1..7 all 0xFF */
    bool all_ff = true;
    for(int i = 1; i < 8; i++)
        if(b[i] != 0xFF) all_ff = false;
    if(all_ff) return;

    uint8_t actual_crc = (uint8_t)(hcs362_get_bit(b, 65) | (hcs362_get_bit(b, 66) << 1));
    if(actual_crc != hcs362_crc(b)) return; /* DECODE_FAIL_MIC */

    uint32_t hop = 0, fix = 0;
    for(size_t i = 0; i < 32; i++) hop |= ((uint32_t)hcs362_get_bit(b, i)) << i;
    for(size_t i = 0; i < 32; i++) fix |= ((uint32_t)hcs362_get_bit(b, 32 + i)) << i;

    uint32_t serial = fix & 0x0FFFFFFFu;
    uint8_t btn = (uint8_t)(fix >> 28);

    instance->generic.serial = serial;
    instance->generic.btn = btn;
    instance->vlow = hcs362_get_bit(b, 64);
    instance->queue =
        (uint8_t)(hcs362_get_bit(b, 67) | (hcs362_get_bit(b, 68) << 1));
    instance->generic.data = (uint64_t)fix << 32 | hop;
    instance->generic.data_count_bit = HCS362_FRAME_BITS;

    uint16_t cnt = 0;
    const char* name = "Unknown";
    if(hcs362_keeloq_solve(instance->keystore, fix, hop, btn, serial, &cnt, &name)) {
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

void subghz_protocol_decoder_microchip_hcs362_feed(void* context, bool level, uint32_t duration) {
    furi_assert(context);
    SubGhzProtocolDecoderMicrochipHcs362* instance = context;
    const SubGhzBlockConst* c = &subghz_protocol_microchip_hcs362_const;

    switch(instance->decoder.parser_step) {
    case Hcs362DecoderStepReset:
        if(!level && (duration >= (uint32_t)c->te_short * 3) &&
           (duration < (uint32_t)c->te_short * 8)) {
            /* the 3·TE gap at the end of the 12-pulse preamble */
            instance->decoder.parser_step = Hcs362DecoderStepSaveDuration;
            instance->decoder.decode_count_bit = 0;
            memset(instance->data_bytes, 0, HCS362_FRAME_BYTES);
        }
        break;
    case Hcs362DecoderStepSaveDuration:
        if(level) {
            instance->decoder.te_last = duration;
            instance->decoder.parser_step = Hcs362DecoderStepCheckDuration;
        }
        break;
    case Hcs362DecoderStepCheckDuration:
        if(!level) {
            if(duration >= (uint32_t)c->te_long * 3) {
                if(instance->decoder.decode_count_bit == HCS362_FRAME_BITS) {
                    hcs362_on_frame(instance);
                }
                instance->decoder.parser_step = Hcs362DecoderStepReset;
                instance->decoder.decode_count_bit = 0;
                break;
            }
            uint8_t bit;
            if((DURATION_DIFF(instance->decoder.te_last, c->te_short) < c->te_delta) &&
               (DURATION_DIFF(duration, c->te_long) < c->te_delta * 2)) {
                bit = 1;
            } else if(
                (DURATION_DIFF(instance->decoder.te_last, c->te_long) < c->te_delta * 2) &&
                (DURATION_DIFF(duration, c->te_short) < c->te_delta)) {
                bit = 0;
            } else {
                instance->decoder.parser_step = Hcs362DecoderStepReset;
                break;
            }
            if(instance->decoder.decode_count_bit < HCS362_FRAME_BITS) {
                hcs362_set_bit(
                    instance->data_bytes, instance->decoder.decode_count_bit, bit);
                instance->decoder.decode_count_bit++;
            }
            instance->decoder.parser_step = Hcs362DecoderStepSaveDuration;
        } else {
            instance->decoder.parser_step = Hcs362DecoderStepReset;
        }
        break;
    }
}

SubGhzProtocolStatus subghz_protocol_decoder_microchip_hcs362_serialize(
    void* context,
    FlipperFormat* flipper_format,
    SubGhzRadioPreset* preset) {
    furi_assert(context);
    SubGhzProtocolDecoderMicrochipHcs362* instance = context;
    SubGhzProtocolStatus res =
        subghz_block_generic_serialize(&instance->generic, flipper_format, preset);
    if((res == SubGhzProtocolStatusOk) && instance->manufacture_name &&
       !flipper_format_write_string_cstr(
           flipper_format, "Manufacture", instance->manufacture_name)) {
        res = SubGhzProtocolStatusError;
    }
    return res;
}

SubGhzProtocolStatus subghz_protocol_decoder_microchip_hcs362_deserialize(
    void* context,
    FlipperFormat* flipper_format) {
    furi_assert(context);
    SubGhzProtocolDecoderMicrochipHcs362* instance = context;
    SubGhzProtocolStatus res = subghz_block_generic_deserialize_check_count_bit(
        &instance->generic, flipper_format, HCS362_FRAME_BITS);
    if(res != SubGhzProtocolStatusOk) return res;
    if(flipper_format_read_string(
           flipper_format, "Manufacture", instance->manufacture_from_file)) {
        instance->manufacture_name = furi_string_get_cstr(instance->manufacture_from_file);
    }
    return SubGhzProtocolStatusOk;
}

void subghz_protocol_decoder_microchip_hcs362_get_string(void* context, FuriString* output) {
    furi_assert(context);
    SubGhzProtocolDecoderMicrochipHcs362* instance = context;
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
        "Sn:%07lX Btn:%X Cnt:%04lX VLOW:%u Q:%u\r\n",
        SUBGHZ_PROTOCOL_MICROCHIP_HCS362_NAME,
        instance->manufacture_name ? instance->manufacture_name : "Unknown",
        (unsigned long)fix,
        (unsigned long)hop,
        (unsigned long)instance->generic.serial,
        display_btn,
        (unsigned long)instance->generic.cnt,
        instance->vlow,
        instance->queue);
}

/* ---------- encoder ---------- */

void* subghz_protocol_encoder_microchip_hcs362_alloc(SubGhzEnvironment* environment) {
    SubGhzProtocolEncoderMicrochipHcs362* instance =
        malloc(sizeof(SubGhzProtocolEncoderMicrochipHcs362));
    furi_check(instance);
    memset(instance, 0, sizeof(*instance));
    instance->base.protocol = &subghz_protocol_microchip_hcs362;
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

void subghz_protocol_encoder_microchip_hcs362_free(void* context) {
    furi_assert(context);
    SubGhzProtocolEncoderMicrochipHcs362* instance = context;
    furi_string_free(instance->manufacture_from_file);
    free(instance->encoder.upload);
    free(instance);
}

static uint32_t hcs362_encode_hop(
    SubGhzKeystore* keystore,
    const char* manufacture_name,
    uint32_t serial,
    uint8_t btn,
    uint16_t cnt) {
    uint32_t fix = ((uint32_t)btn << 28) | (serial & 0x0FFFFFFFu);
    uint32_t plain = hcs362_plain(btn, serial, (uint16_t)(cnt + 1));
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

static uint8_t hcs362_button(uint8_t original) {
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

static size_t hcs362_build_upload(SubGhzProtocolEncoderMicrochipHcs362* instance) {
    const SubGhzBlockConst* c = &subghz_protocol_microchip_hcs362_const;
    uint8_t btn = hcs362_button(instance->generic.btn);
    uint32_t fix = ((uint32_t)btn << 28) | (instance->generic.serial & 0x0FFFFFFFu);
    uint32_t hop = hcs362_encode_hop(
        instance->keystore,
        instance->manufacture_name,
        instance->generic.serial,
        btn,
        (uint16_t)instance->generic.cnt);

    uint8_t frame[HCS362_FRAME_BYTES];
    hcs362_pack(frame, hop, fix, instance->vlow, instance->queue);
    instance->generic.cnt = (uint16_t)(instance->generic.cnt + 1);

    size_t n = 0;
    LevelDuration* up = instance->encoder.upload;
    for(int i = 0; i < 12 && n + 2 < instance->encoder.size_upload; i++) {
        up[n++] = level_duration_make(true, c->te_short);
        up[n++] = level_duration_make(false, (i == 11) ? c->te_short * 3 : c->te_short);
    }
    for(size_t i = 0; i < HCS362_FRAME_BITS && n + 2 < instance->encoder.size_upload; i++) {
        if(hcs362_get_bit(frame, i)) {
            up[n++] = level_duration_make(true, c->te_short);
            up[n++] = level_duration_make(false, c->te_long);
        } else {
            up[n++] = level_duration_make(true, c->te_long);
            up[n++] = level_duration_make(false, c->te_short);
        }
    }
    up[n++] = level_duration_make(false, c->te_short * 20);
    return n;
}

bool subghz_protocol_microchip_hcs362_create_data(
    void* context,
    FlipperFormat* flipper_format,
    uint32_t serial,
    uint8_t btn,
    uint16_t cnt,
    const char* manufacture_name,
    SubGhzRadioPreset* preset) {
    furi_assert(context);
    SubGhzProtocolEncoderMicrochipHcs362* instance = context;
    instance->generic.serial = serial;
    instance->generic.btn = btn;
    instance->generic.cnt = cnt;
    instance->manufacture_name = manufacture_name;
    instance->generic.data_count_bit = HCS362_FRAME_BITS;

    uint32_t fix = ((uint32_t)btn << 28) | (serial & 0x0FFFFFFFu);
    uint32_t hop = hcs362_encode_hop(instance->keystore, manufacture_name, serial, btn, cnt);
    instance->generic.data = (uint64_t)fix << 32 | hop;

    SubGhzProtocolStatus res =
        subghz_block_generic_serialize(&instance->generic, flipper_format, preset);
    if((res == SubGhzProtocolStatusOk) && manufacture_name) {
        flipper_format_write_string_cstr(flipper_format, "Manufacture", manufacture_name);
    }
    return res == SubGhzProtocolStatusOk;
}

SubGhzProtocolStatus subghz_protocol_encoder_microchip_hcs362_deserialize(
    void* context,
    FlipperFormat* flipper_format) {
    furi_assert(context);
    SubGhzProtocolEncoderMicrochipHcs362* instance = context;
    SubGhzProtocolStatus res = subghz_block_generic_deserialize_check_count_bit(
        &instance->generic, flipper_format, HCS362_FRAME_BITS);
    if(res != SubGhzProtocolStatusOk) return res;
    if(flipper_format_read_string(
           flipper_format, "Manufacture", instance->manufacture_from_file)) {
        instance->manufacture_name = furi_string_get_cstr(instance->manufacture_from_file);
    }
    if(!subghz_custom_btn_has_original())
        subghz_custom_btn_set_original(instance->generic.btn);
    subghz_custom_btn_set_max(4);

    instance->encoder.size_upload = hcs362_build_upload(instance);
    instance->encoder.front = 0;
    instance->encoder.is_running = true;
    return SubGhzProtocolStatusOk;
}

void subghz_protocol_encoder_microchip_hcs362_stop(void* context) {
    furi_assert(context);
    SubGhzProtocolEncoderMicrochipHcs362* instance = context;
    instance->encoder.is_running = false;
}

LevelDuration subghz_protocol_encoder_microchip_hcs362_yield(void* context) {
    SubGhzProtocolEncoderMicrochipHcs362* instance = context;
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
