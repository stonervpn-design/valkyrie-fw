// RojaFlex shutter / remote Sub-GHz protocol for Valkyrie.
//
// Ported from KAT (BSD-3-Clause) src/protocols/rojaflex.rs, itself a port of rtl_433
// src/devices/rojaflex.c (GPL-2.0, -R 187). Static / fixed code, replay only.
//
// Air format: FSK PCM (FM, 433.92 MHz), 100 us per bit NRZ, upper tone = 1. A package
// is a run of bits ended by the carrier stopping (a LOW longer than 32 bit periods).
//   Preamble + sync (searched): aa aa d3 91 d3 91 (48 bits)
//   Message: SS KKKKKK ?CDDDD TTTT CCCC
//     byte0   = size (0x08)
//     byte1-4 = 28-bit installation ID + 4-bit channel (low nibble of byte4)
//     byte5   = command, byte6 = value, byte7-8 = 16-bit token
//     byte9-10 = CRC-16/CMS (poly 0x8005, init 0xFFFF)  -- 88-bit frames only
//   A 72-bit (bridge) frame carries no CRC; byte8 = Token II = sum of bytes 1..7.
//
// Integrity: 88-bit frames are validated against the CRC; 72-bit frames against the
// Token II sum. A frame that fails is rejected (no callback). The frame is a fixed
// code, so the encoder re-emits the stored bits verbatim (CRC/token carried as-is).
//
// Storage: generic.data = message bits 0..63, generic.data_2 = message bits 64..87
// (left-aligned in data_2). generic.data_count_bit = 88 or 72.

#include "rojaflex.h"

#include "../blocks/decoder.h"
#include "../blocks/encoder.h"
#include "../blocks/generic.h"

#include <string.h>

#define RJ_BIT_US          100u
#define RJ_TOL_US          40u
#define RJ_CARRIER_OFF_US  3200u // LOW > 32 bit periods = carrier off
#define RJ_FRAME_BITS_CRC  88u
#define RJ_FRAME_BITS_MIN  72u
#define RJ_REPEAT_GAP_US   80000u
#define RJ_REPEAT_COUNT    3u
#define RJ_UPLOAD_CAPACITY 1024u
#define RJ_BITS_MAX        512u
#define RJ_PREAMBLE_BITS   48u

static const uint8_t RJ_PREAMBLE[6] = {0xaa, 0xaa, 0xd3, 0x91, 0xd3, 0x91};

struct SubGhzProtocolDecoderRojaflex {
    SubGhzProtocolDecoderBase base;
    SubGhzBlockDecoder decoder;
    SubGhzBlockGeneric generic;

    uint8_t bits[RJ_BITS_MAX / 8];
    uint16_t nbits;
};

struct SubGhzProtocolEncoderRojaflex {
    SubGhzProtocolEncoderBase base;
    SubGhzProtocolBlockEncoder encoder;
    SubGhzBlockGeneric generic;
};

static void rj_reset_soft(SubGhzProtocolDecoderRojaflex* instance);
static void rj_parse_fields(SubGhzBlockGeneric* instance);

const SubGhzProtocolDecoder subghz_protocol_rojaflex_decoder = {
    .alloc = subghz_protocol_decoder_rojaflex_alloc,
    .free = subghz_protocol_decoder_rojaflex_free,
    .feed = subghz_protocol_decoder_rojaflex_feed,
    .reset = subghz_protocol_decoder_rojaflex_reset,
    .get_hash_data = subghz_protocol_decoder_rojaflex_get_hash_data,
    .serialize = subghz_protocol_decoder_rojaflex_serialize,
    .deserialize = subghz_protocol_decoder_rojaflex_deserialize,
    .get_string = subghz_protocol_decoder_rojaflex_get_string,
};

const SubGhzProtocolEncoder subghz_protocol_rojaflex_encoder = {
    .alloc = subghz_protocol_encoder_rojaflex_alloc,
    .free = subghz_protocol_encoder_rojaflex_free,
    .deserialize = subghz_protocol_encoder_rojaflex_deserialize,
    .stop = subghz_protocol_encoder_rojaflex_stop,
    .yield = subghz_protocol_encoder_rojaflex_yield,
};

const SubGhzProtocol subghz_protocol_rojaflex = {
    .name = SUBGHZ_PROTOCOL_ROJAFLEX_NAME,
    .type = SubGhzProtocolTypeStatic,
    .flag = SubGhzProtocolFlag_433 | SubGhzProtocolFlag_FM | SubGhzProtocolFlag_Decodable |
            SubGhzProtocolFlag_Load | SubGhzProtocolFlag_Save | SubGhzProtocolFlag_Send,
    .decoder = &subghz_protocol_rojaflex_decoder,
    .encoder = &subghz_protocol_rojaflex_encoder,
};

// ---- shared helpers ----

// rtl_433 crc16 (MSB-first), poly 0x8005, init 0xFFFF.
static uint16_t rj_crc16(const uint8_t* data, size_t n, uint16_t poly, uint16_t init) {
    uint16_t crc = init;
    for(size_t b = 0; b < n; b++) {
        crc ^= (uint16_t)data[b] << 8;
        for(uint8_t i = 0; i < 8; i++) {
            if(crc & 0x8000u) {
                crc = (uint16_t)((crc << 1) ^ poly);
            } else {
                crc = (uint16_t)(crc << 1);
            }
        }
    }
    return crc;
}

// Pack message bytes (count bits) into generic.data / data_2 (MSB first).
static void rj_pack(SubGhzBlockGeneric* instance, const uint8_t* msg, uint16_t count) {
    uint64_t hi = 0, lo = 0;
    for(uint16_t i = 0; i < count; i++) {
        bool bit = (msg[i / 8] >> (7u - (i % 8))) & 1u;
        if(i < 64) {
            hi = (hi << 1) | (bit ? 1u : 0u);
        } else {
            lo = (lo << 1) | (bit ? 1u : 0u);
        }
    }
    // left-align data_2 so the top bit is message bit 64
    if(count > 64) {
        lo <<= (64u - (count - 64u));
    } else {
        lo = 0;
    }
    instance->data = hi;
    instance->data_2 = lo;
    instance->data_count_bit = count;
}

// Unpack generic.data / data_2 back into message bytes.
static void rj_unpack(const SubGhzBlockGeneric* instance, uint8_t* msg, uint16_t count) {
    memset(msg, 0, (count + 7u) / 8u);
    for(uint16_t i = 0; i < count; i++) {
        bool bit;
        if(i < 64) {
            bit = (instance->data >> (63u - i)) & 1u;
        } else {
            bit = (instance->data_2 >> (63u - (i - 64u))) & 1u;
        }
        if(bit) msg[i / 8] |= (uint8_t)(0x80u >> (i % 8));
    }
}

// 88-bit = CRC check; 72-bit = Token II sum (byte8 = sum bytes 1..7).
static bool rj_frame_valid(const uint8_t* msg, uint16_t count) {
    if(count == RJ_FRAME_BITS_CRC) {
        uint16_t crc_msg = (uint16_t)((uint16_t)msg[9] << 8 | msg[10]);
        return crc_msg == rj_crc16(msg, 9, 0x8005u, 0xffffu);
    }
    if(count == RJ_FRAME_BITS_MIN) {
        uint8_t sum = 0;
        for(uint8_t i = 1; i < 8; i++) {
            sum = (uint8_t)(sum + msg[i]);
        }
        return msg[8] == sum;
    }
    return false;
}

static void rj_parse_fields(SubGhzBlockGeneric* instance) {
    uint8_t msg[11];
    rj_unpack(instance, msg, instance->data_count_bit);
    instance->serial = ((uint32_t)msg[1] << 20) | ((uint32_t)msg[2] << 12) |
                       ((uint32_t)msg[3] << 4) | ((uint32_t)msg[4] >> 4);
    instance->btn = msg[5];
    instance->cnt = (uint32_t)((msg[4] & 0x0Fu)); // channel
    instance->crc_check = rj_frame_valid(msg, instance->data_count_bit) ? 1u : 0u;
}

// ---------------------------- encoder ----------------------------

static size_t rj_emit_bits(
    LevelDuration* up,
    size_t i,
    size_t cap,
    const uint8_t* bytes,
    uint16_t nbits) {
    // NRZ: merge consecutive same-level bits into one pulse.
    bool have = false;
    bool cur = false;
    uint32_t run = 0;
    for(uint16_t k = 0; k < nbits; k++) {
        bool bit = (bytes[k / 8] >> (7u - (k % 8))) & 1u;
        if(have && bit == cur) {
            run += RJ_BIT_US;
        } else {
            if(have && i < cap) up[i++] = level_duration_make(cur, run);
            cur = bit;
            run = RJ_BIT_US;
            have = true;
        }
    }
    if(have && i < cap) up[i++] = level_duration_make(cur, run);
    return i;
}

static bool rj_get_upload(SubGhzProtocolEncoderRojaflex* instance) {
    LevelDuration* up = instance->encoder.upload;
    const size_t cap = RJ_UPLOAD_CAPACITY;
    size_t i = 0;
    uint16_t count = instance->generic.data_count_bit;

    // preamble (extra 0xaa padding) + sync + message, replayed verbatim
    uint8_t frame[8 + 11];
    uint8_t pre[8] = {0xaa, 0xaa, 0xaa, 0xaa, 0xd3, 0x91, 0xd3, 0x91};
    memcpy(frame, pre, 8);
    rj_unpack(&instance->generic, frame + 8, count);
    uint16_t total_bits = (uint16_t)(64u + count);

    i = rj_emit_bits(up, i, cap, frame, total_bits);
    if(i < cap) up[i++] = level_duration_make(false, RJ_REPEAT_GAP_US);

    instance->encoder.size_upload = i;
    return i > 0 && i < cap;
}

void* subghz_protocol_encoder_rojaflex_alloc(SubGhzEnvironment* environment) {
    UNUSED(environment);
    SubGhzProtocolEncoderRojaflex* instance = malloc(sizeof(SubGhzProtocolEncoderRojaflex));
    memset(instance, 0, sizeof(SubGhzProtocolEncoderRojaflex));
    instance->base.protocol = &subghz_protocol_rojaflex;
    instance->generic.protocol_name = instance->base.protocol->name;
    instance->encoder.repeat = RJ_REPEAT_COUNT;
    instance->encoder.size_upload = RJ_UPLOAD_CAPACITY;
    instance->encoder.upload = malloc(instance->encoder.size_upload * sizeof(LevelDuration));
    instance->encoder.is_running = false;
    return instance;
}

void subghz_protocol_encoder_rojaflex_free(void* context) {
    furi_check(context);
    SubGhzProtocolEncoderRojaflex* instance = context;
    free(instance->encoder.upload);
    free(instance);
}

SubGhzProtocolStatus
    subghz_protocol_encoder_rojaflex_deserialize(void* context, FlipperFormat* flipper_format) {
    furi_check(context);
    SubGhzProtocolEncoderRojaflex* instance = context;
    SubGhzProtocolStatus ret = subghz_block_generic_deserialize(&instance->generic, flipper_format);
    if(ret != SubGhzProtocolStatusOk) return ret;
    if(instance->generic.data_count_bit != RJ_FRAME_BITS_CRC &&
       instance->generic.data_count_bit != RJ_FRAME_BITS_MIN) {
        return SubGhzProtocolStatusErrorValueBitCount;
    }
    uint8_t d2[sizeof(uint64_t)] = {0};
    if(subghz_block_read_hex(flipper_format, "Data2", d2, sizeof(d2))) {
        uint64_t lo = 0;
        for(uint8_t i = 0; i < 8; i++) {
            lo = (lo << 8) | d2[i];
        }
        instance->generic.data_2 = lo;
    }
    rj_parse_fields(&instance->generic);
    flipper_format_read_uint32(flipper_format, "Repeat", (uint32_t*)&instance->encoder.repeat, 1);
    instance->encoder.front = 0;
    if(!rj_get_upload(instance)) return SubGhzProtocolStatusErrorEncoderGetUpload;
    instance->encoder.is_running = true;
    return SubGhzProtocolStatusOk;
}

void subghz_protocol_encoder_rojaflex_stop(void* context) {
    SubGhzProtocolEncoderRojaflex* instance = context;
    instance->encoder.is_running = false;
    instance->encoder.front = 0;
}

LevelDuration subghz_protocol_encoder_rojaflex_yield(void* context) {
    SubGhzProtocolEncoderRojaflex* instance = context;
    if(instance->encoder.repeat == 0 || !instance->encoder.is_running ||
       instance->encoder.size_upload == 0) {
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

// ---------------------------- decoder ----------------------------

void* subghz_protocol_decoder_rojaflex_alloc(SubGhzEnvironment* environment) {
    UNUSED(environment);
    SubGhzProtocolDecoderRojaflex* instance = malloc(sizeof(SubGhzProtocolDecoderRojaflex));
    memset(instance, 0, sizeof(SubGhzProtocolDecoderRojaflex));
    instance->base.protocol = &subghz_protocol_rojaflex;
    instance->generic.protocol_name = instance->base.protocol->name;
    rj_reset_soft(instance);
    return instance;
}

void subghz_protocol_decoder_rojaflex_free(void* context) {
    furi_check(context);
    free(context);
}

static void rj_reset_soft(SubGhzProtocolDecoderRojaflex* instance) {
    instance->nbits = 0;
    memset(instance->bits, 0, sizeof(instance->bits));
}

void subghz_protocol_decoder_rojaflex_reset(void* context) {
    furi_check(context);
    rj_reset_soft(context);
}

static bool rj_bit_at(const uint8_t* buf, uint16_t i) {
    return (buf[i / 8] >> (7u - (i % 8))) & 1u;
}

// Find the 48-bit preamble/sync; return start index or nbits if not found.
static uint16_t rj_search_preamble(const SubGhzProtocolDecoderRojaflex* instance) {
    if(instance->nbits < RJ_PREAMBLE_BITS) return instance->nbits;
    for(uint16_t s = 0; s + RJ_PREAMBLE_BITS <= instance->nbits; s++) {
        bool ok = true;
        for(uint16_t k = 0; k < RJ_PREAMBLE_BITS; k++) {
            bool want = (RJ_PREAMBLE[k / 8] >> (7u - (k % 8))) & 1u;
            if(rj_bit_at(instance->bits, (uint16_t)(s + k)) != want) {
                ok = false;
                break;
            }
        }
        if(ok) return s;
    }
    return instance->nbits;
}

static void rj_finalize(SubGhzProtocolDecoderRojaflex* instance) {
    uint16_t start = rj_search_preamble(instance);
    if(start >= instance->nbits) {
        rj_reset_soft(instance);
        return;
    }
    uint16_t avail = (uint16_t)(instance->nbits - start - RJ_PREAMBLE_BITS);
    uint16_t count = 0;
    if(avail >= RJ_FRAME_BITS_CRC) {
        count = RJ_FRAME_BITS_CRC;
    } else if(avail >= RJ_FRAME_BITS_MIN) {
        count = RJ_FRAME_BITS_MIN;
    } else {
        rj_reset_soft(instance);
        return;
    }

    uint8_t msg[11];
    memset(msg, 0, sizeof(msg));
    uint16_t base = (uint16_t)(start + RJ_PREAMBLE_BITS);
    for(uint16_t i = 0; i < count; i++) {
        if(rj_bit_at(instance->bits, (uint16_t)(base + i))) {
            msg[i / 8] |= (uint8_t)(0x80u >> (i % 8));
        }
    }

    if(rj_frame_valid(msg, count)) {
        rj_pack(&instance->generic, msg, count);
        rj_parse_fields(&instance->generic);
        if(instance->base.callback) {
            instance->base.callback(&instance->base, instance->base.context);
        }
    }
    rj_reset_soft(instance);
}

static void rj_push_run(SubGhzProtocolDecoderRojaflex* instance, bool level, uint16_t nbits) {
    for(uint16_t k = 0; k < nbits; k++) {
        if(instance->nbits >= RJ_BITS_MAX) {
            rj_reset_soft(instance);
            return;
        }
        if(level) {
            instance->bits[instance->nbits / 8] |= (uint8_t)(0x80u >> (instance->nbits % 8));
        }
        instance->nbits++;
    }
}

void subghz_protocol_decoder_rojaflex_feed(void* context, bool level, uint32_t duration) {
    furi_check(context);
    SubGhzProtocolDecoderRojaflex* instance = context;

    // carrier off: a long LOW ends the package
    if(!level && duration >= RJ_CARRIER_OFF_US) {
        if(instance->nbits > 0) rj_finalize(instance);
        return;
    }
    // ignore idle LOW before any bits (keeps the buffer aligned to the first tone)
    if(!level && instance->nbits == 0) return;

    uint16_t n = (uint16_t)((duration + RJ_BIT_US / 2u) / RJ_BIT_US);
    if(n == 0) n = 1;
    rj_push_run(instance, level, n);
}

uint8_t subghz_protocol_decoder_rojaflex_get_hash_data(void* context) {
    furi_check(context);
    SubGhzProtocolDecoderRojaflex* instance = context;
    uint64_t mix = instance->generic.data ^ instance->generic.data_2;
    return (uint8_t)(mix ^ (mix >> 8) ^ (mix >> 16) ^ (mix >> 24) ^ (mix >> 32) ^ (mix >> 40));
}

SubGhzProtocolStatus subghz_protocol_decoder_rojaflex_serialize(
    void* context,
    FlipperFormat* flipper_format,
    SubGhzRadioPreset* preset) {
    furi_check(context);
    SubGhzProtocolDecoderRojaflex* instance = context;
    SubGhzProtocolStatus ret =
        subghz_block_generic_serialize(&instance->generic, flipper_format, preset);
    if(ret == SubGhzProtocolStatusOk) {
        subghz_block_write_hex(flipper_format, "Data2", instance->generic.data_2, sizeof(uint64_t));
    }
    return ret;
}

SubGhzProtocolStatus
    subghz_protocol_decoder_rojaflex_deserialize(void* context, FlipperFormat* flipper_format) {
    furi_check(context);
    SubGhzProtocolDecoderRojaflex* instance = context;
    SubGhzProtocolStatus ret = subghz_block_generic_deserialize(&instance->generic, flipper_format);
    if(ret != SubGhzProtocolStatusOk) return ret;
    if(instance->generic.data_count_bit != RJ_FRAME_BITS_CRC &&
       instance->generic.data_count_bit != RJ_FRAME_BITS_MIN) {
        return SubGhzProtocolStatusErrorValueBitCount;
    }
    uint8_t d2[sizeof(uint64_t)] = {0};
    if(subghz_block_read_hex(flipper_format, "Data2", d2, sizeof(d2))) {
        uint64_t lo = 0;
        for(uint8_t i = 0; i < 8; i++) {
            lo = (lo << 8) | d2[i];
        }
        instance->generic.data_2 = lo;
    }
    rj_parse_fields(&instance->generic);
    return SubGhzProtocolStatusOk;
}

static const char* rj_btn_name(uint8_t code) {
    switch(code) {
    case 0x0a:
        return "Stop";
    case 0x1a:
        return "Up";
    case 0x8a:
        return "Down";
    case 0x9a:
        return "Save pos";
    case 0xda:
        return "Go saved";
    case 0xea:
        return "Req Status";
    case 0x85:
        return "Pos 0%";
    case 0x95:
        return "Pos 20%";
    case 0xA5:
        return "Pos 40%";
    case 0xB5:
        return "Pos 60%";
    case 0xC5:
        return "Pos 80%";
    case 0xD5:
        return "Pos 100%";
    default:
        return "unknown";
    }
}

void subghz_protocol_decoder_rojaflex_get_string(void* context, FuriString* output) {
    furi_check(context);
    SubGhzProtocolDecoderRojaflex* instance = context;
    rj_parse_fields(&instance->generic);
    furi_string_cat_printf(
        output,
        "%s %ubit\r\n"
        "ID:%07lX Ch:%lu\r\n"
        "Cmd:%s (%02X)",
        instance->generic.protocol_name,
        (unsigned)instance->generic.data_count_bit,
        (unsigned long)instance->generic.serial,
        (unsigned long)instance->generic.cnt,
        rj_btn_name(instance->generic.btn),
        instance->generic.btn);
}
