// Renault 1-Button Sub-GHz protocol for Valkyrie.
//
// Old one-button Renault remote (board dated 1999, 8-pin chip + SAW resonator).
// Ported from KAT (BSD-3-Clause) src/protocols/renault_one_button.rs.
//
// Air format: Manchester, 473 us per half bit (OOK / AM, 433.87 MHz).
//   A logical 1 = carrier(HIGH 473) then pause(LOW 473); a 0 = pause then carrier.
//   A copy is >=2 leading 0 bits, the 72-bit frame, a closing carrier half bit
//   (which with the pause after it reads as a 1 bit), then a gap. 2-4 copies.
//
// Frame (72 bits, MSB first == 9 bytes whose XOR is 0):
//   [0..1]   00  (lead)
//   [2..3]   11
//   [4..27]  24-bit serial (ID)
//   [28..63] 36-bit rolling payload
//   [64..71] 8-bit check: XOR of all nine bytes == 0
// The rolling payload is opaque (no derivable counter) so the encoder REPLAYS the
// captured frame. It only recomputes the XOR check so a freshly built frame is valid.
//
// Storage: generic.data = frame bits 0..63, generic.data_2 = the check byte (bits 64..71).

#include "renault_one_button.h"

#include "../blocks/decoder.h"
#include "../blocks/encoder.h"
#include "../blocks/generic.h"

#include <string.h>

#define RN_TE_US           473u
#define RN_TOL_US          190u
#define RN_FRAME_BITS      72u
#define RN_LEAD_ZEROS      3u
#define RN_REPEAT_GAP_US   14000u
#define RN_REPEAT_COUNT    4u
#define RN_UPLOAD_CAPACITY 512u
#define RN_HALVES_MAX      320u
#define RN_BITS_MAX        180u

typedef enum {
    RenaultOneButtonDecoderStepReset = 0,
    RenaultOneButtonDecoderStepCollect,
} RenaultOneButtonDecoderStep;

struct SubGhzProtocolDecoderRenaultOneButton {
    SubGhzProtocolDecoderBase base;
    SubGhzBlockDecoder decoder;
    SubGhzBlockGeneric generic;

    uint8_t halves[RN_HALVES_MAX]; // collected manchester half bits (0/1 levels)
    uint16_t nhalves;
};

struct SubGhzProtocolEncoderRenaultOneButton {
    SubGhzProtocolEncoderBase base;
    SubGhzProtocolBlockEncoder encoder;
    SubGhzBlockGeneric generic;
};

static void rn_reset_soft(SubGhzProtocolDecoderRenaultOneButton* instance);
static void rn_parse_fields(SubGhzBlockGeneric* instance);

const SubGhzProtocolDecoder subghz_protocol_renault_one_button_decoder = {
    .alloc = subghz_protocol_decoder_renault_one_button_alloc,
    .free = subghz_protocol_decoder_renault_one_button_free,
    .feed = subghz_protocol_decoder_renault_one_button_feed,
    .reset = subghz_protocol_decoder_renault_one_button_reset,
    .get_hash_data = subghz_protocol_decoder_renault_one_button_get_hash_data,
    .serialize = subghz_protocol_decoder_renault_one_button_serialize,
    .deserialize = subghz_protocol_decoder_renault_one_button_deserialize,
    .get_string = subghz_protocol_decoder_renault_one_button_get_string,
};

const SubGhzProtocolEncoder subghz_protocol_renault_one_button_encoder = {
    .alloc = subghz_protocol_encoder_renault_one_button_alloc,
    .free = subghz_protocol_encoder_renault_one_button_free,
    .deserialize = subghz_protocol_encoder_renault_one_button_deserialize,
    .stop = subghz_protocol_encoder_renault_one_button_stop,
    .yield = subghz_protocol_encoder_renault_one_button_yield,
};

const SubGhzProtocol subghz_protocol_renault_one_button = {
    .name = SUBGHZ_PROTOCOL_RENAULT_ONE_BUTTON_NAME,
    .type = SubGhzProtocolTypeStatic,
    .flag = SubGhzProtocolFlag_433 | SubGhzProtocolFlag_AM | SubGhzProtocolFlag_Decodable |
            SubGhzProtocolFlag_Load | SubGhzProtocolFlag_Save | SubGhzProtocolFlag_Send,
    .decoder = &subghz_protocol_renault_one_button_decoder,
    .encoder = &subghz_protocol_renault_one_button_encoder,
};

// ---- shared checksum / field helpers ----

static uint8_t rn_xor_bytes(uint64_t data) {
    uint8_t x = 0;
    for(uint8_t i = 0; i < 8; i++) {
        x ^= (uint8_t)((data >> (8u * i)) & 0xFFu);
    }
    return x;
}

// XOR of the nine bytes == 0, top nibble (lead 00 + 11) == 0x3, serial != 0.
static bool rn_frame_valid(uint64_t data, uint8_t check) {
    uint32_t serial = (uint32_t)((data >> 36) & 0xFFFFFFul);
    return ((rn_xor_bytes(data) ^ check) == 0u) && ((data >> 60) == 0x3u) && (serial != 0u);
}

static void rn_parse_fields(SubGhzBlockGeneric* instance) {
    const uint64_t data = instance->data;
    instance->serial = (uint32_t)((data >> 36) & 0xFFFFFFul);
    instance->data_3 = data & 0xFFFFFFFFFull; // 36-bit rolling payload
    instance->crc = (uint8_t)instance->data_2; // check byte
    instance->crc_check = rn_frame_valid(data, (uint8_t)instance->data_2) ? 1u : 0u;
    instance->data_count_bit = RN_FRAME_BITS;
}

// ---------------------------- encoder ----------------------------

static size_t rn_emit(LevelDuration* up, size_t i, size_t cap, bool level, uint32_t us) {
    if(i > 0 && level_duration_get_level(up[i - 1]) == level) {
        uint32_t prev = level_duration_get_duration(up[i - 1]);
        up[i - 1] = level_duration_make(level, prev + us);
        return i;
    }
    if(i < cap) up[i++] = level_duration_make(level, us);
    return i;
}

// Manchester: 1 = carrier(HIGH) then pause(LOW); 0 = pause(LOW) then carrier(HIGH).
static size_t rn_emit_bit(LevelDuration* up, size_t i, size_t cap, bool bit) {
    if(bit) {
        i = rn_emit(up, i, cap, true, RN_TE_US);
        i = rn_emit(up, i, cap, false, RN_TE_US);
    } else {
        i = rn_emit(up, i, cap, false, RN_TE_US);
        i = rn_emit(up, i, cap, true, RN_TE_US);
    }
    return i;
}

static bool rn_get_upload(SubGhzProtocolEncoderRenaultOneButton* instance) {
    LevelDuration* up = instance->encoder.upload;
    const size_t cap = RN_UPLOAD_CAPACITY;
    size_t i = 0;
    const uint64_t data = instance->generic.data;
    const uint8_t check = (uint8_t)instance->generic.data_2;

    for(uint8_t z = 0; z < RN_LEAD_ZEROS; z++) {
        i = rn_emit_bit(up, i, cap, false);
    }
    for(uint8_t b = 0; b < 64; b++) {
        i = rn_emit_bit(up, i, cap, (bool)((data >> (63u - b)) & 1u));
    }
    for(uint8_t b = 0; b < 8; b++) {
        i = rn_emit_bit(up, i, cap, (bool)((check >> (7u - b)) & 1u));
    }
    // closing carrier half bit (reads as a 1 with the trailing pause/gap)
    i = rn_emit(up, i, cap, true, RN_TE_US);
    i = rn_emit(up, i, cap, false, RN_REPEAT_GAP_US);

    instance->encoder.size_upload = i;
    return i > 0 && i < cap;
}

void* subghz_protocol_encoder_renault_one_button_alloc(SubGhzEnvironment* environment) {
    UNUSED(environment);
    SubGhzProtocolEncoderRenaultOneButton* instance =
        malloc(sizeof(SubGhzProtocolEncoderRenaultOneButton));
    memset(instance, 0, sizeof(SubGhzProtocolEncoderRenaultOneButton));
    instance->base.protocol = &subghz_protocol_renault_one_button;
    instance->generic.protocol_name = instance->base.protocol->name;
    instance->encoder.repeat = RN_REPEAT_COUNT;
    instance->encoder.size_upload = RN_UPLOAD_CAPACITY;
    instance->encoder.upload = malloc(instance->encoder.size_upload * sizeof(LevelDuration));
    instance->encoder.is_running = false;
    return instance;
}

void subghz_protocol_encoder_renault_one_button_free(void* context) {
    furi_check(context);
    SubGhzProtocolEncoderRenaultOneButton* instance = context;
    free(instance->encoder.upload);
    free(instance);
}

SubGhzProtocolStatus subghz_protocol_encoder_renault_one_button_deserialize(
    void* context,
    FlipperFormat* flipper_format) {
    furi_check(context);
    SubGhzProtocolEncoderRenaultOneButton* instance = context;
    SubGhzProtocolStatus ret = subghz_block_generic_deserialize(&instance->generic, flipper_format);
    if(ret != SubGhzProtocolStatusOk) return ret;
    if(instance->generic.data_count_bit != RN_FRAME_BITS) {
        return SubGhzProtocolStatusErrorValueBitCount;
    }
    uint32_t d2 = 0;
    if(flipper_format_read_uint32(flipper_format, "Data2", &d2, 1)) {
        instance->generic.data_2 = d2;
    }
    // Recompute the XOR check from the payload so the transmitted frame is valid.
    instance->generic.data_2 = rn_xor_bytes(instance->generic.data);
    rn_parse_fields(&instance->generic);
    flipper_format_read_uint32(flipper_format, "Repeat", (uint32_t*)&instance->encoder.repeat, 1);
    instance->encoder.front = 0;
    if(!rn_get_upload(instance)) return SubGhzProtocolStatusErrorEncoderGetUpload;
    instance->encoder.is_running = true;
    return SubGhzProtocolStatusOk;
}

void subghz_protocol_encoder_renault_one_button_stop(void* context) {
    SubGhzProtocolEncoderRenaultOneButton* instance = context;
    instance->encoder.is_running = false;
    instance->encoder.front = 0;
}

LevelDuration subghz_protocol_encoder_renault_one_button_yield(void* context) {
    SubGhzProtocolEncoderRenaultOneButton* instance = context;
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

void* subghz_protocol_decoder_renault_one_button_alloc(SubGhzEnvironment* environment) {
    UNUSED(environment);
    SubGhzProtocolDecoderRenaultOneButton* instance =
        malloc(sizeof(SubGhzProtocolDecoderRenaultOneButton));
    memset(instance, 0, sizeof(SubGhzProtocolDecoderRenaultOneButton));
    instance->base.protocol = &subghz_protocol_renault_one_button;
    instance->generic.protocol_name = instance->base.protocol->name;
    rn_reset_soft(instance);
    return instance;
}

void subghz_protocol_decoder_renault_one_button_free(void* context) {
    furi_check(context);
    free(context);
}

static void rn_reset_soft(SubGhzProtocolDecoderRenaultOneButton* instance) {
    instance->decoder.parser_step = RenaultOneButtonDecoderStepReset;
    instance->nhalves = 0;
}

void subghz_protocol_decoder_renault_one_button_reset(void* context) {
    furi_check(context);
    rn_reset_soft(context);
}

// Build logical bits from the half-bit buffer at a given phase.
// Returns bit count; bit value 1 = (carrier,pause), 0 = (pause,carrier); a trailing
// lone carrier half is a 1 (closing bit). A violation stops the build.
static uint16_t
    rn_build_bits(const uint8_t* halves, uint16_t n, uint16_t phase, uint8_t* out, uint16_t cap) {
    uint16_t bi = 0;
    uint16_t i = phase;
    while(i < n && bi < cap) {
        if(i + 1 < n) {
            uint8_t a = halves[i], b = halves[i + 1];
            if(a && !b) {
                out[bi++] = 1;
            } else if(!a && b) {
                out[bi++] = 0;
            } else {
                break; // violation
            }
            i += 2;
        } else {
            if(halves[i]) {
                out[bi++] = 1;
            }
            break;
        }
    }
    return bi;
}

static bool rn_try_read_phase(
    SubGhzProtocolDecoderRenaultOneButton* instance,
    uint16_t phase,
    uint64_t* out_data,
    uint8_t* out_check) {
    uint8_t bits[RN_BITS_MAX];
    uint16_t m = rn_build_bits(instance->halves, instance->nhalves, phase, bits, RN_BITS_MAX);
    if(m < RN_FRAME_BITS + 1u) return false;
    if(bits[m - 1] != 1u) return false; // closing 1 bit
    uint16_t start = m - (RN_FRAME_BITS + 1u);
    if(start < 2u) return false;
    if(bits[start - 1] != 0u || bits[start - 2] != 0u) return false; // >=2 lead zeros

    uint64_t data = 0;
    for(uint16_t k = 0; k < 64; k++) {
        data = (data << 1) | bits[start + k];
    }
    uint8_t check = 0;
    for(uint16_t k = 0; k < 8; k++) {
        check = (uint8_t)((check << 1) | bits[start + 64 + k]);
    }
    if(!rn_frame_valid(data, check)) return false;
    *out_data = data;
    *out_check = check;
    return true;
}

static void rn_read_burst(SubGhzProtocolDecoderRenaultOneButton* instance) {
    if(instance->nhalves < RN_FRAME_BITS) {
        rn_reset_soft(instance);
        return;
    }
    uint64_t data = 0;
    uint8_t check = 0;
    bool ok = rn_try_read_phase(instance, 0, &data, &check) ||
              rn_try_read_phase(instance, 1, &data, &check);
    if(ok) {
        instance->generic.data = data;
        instance->generic.data_2 = check;
        instance->generic.data_count_bit = RN_FRAME_BITS;
        rn_parse_fields(&instance->generic);
        if(instance->base.callback) {
            instance->base.callback(&instance->base, instance->base.context);
        }
    }
    rn_reset_soft(instance);
}

static void rn_push_half(SubGhzProtocolDecoderRenaultOneButton* instance, bool level) {
    if(instance->nhalves >= RN_HALVES_MAX) {
        rn_reset_soft(instance);
        return;
    }
    instance->halves[instance->nhalves++] = level ? 1u : 0u;
    instance->decoder.parser_step = RenaultOneButtonDecoderStepCollect;
}

void subghz_protocol_decoder_renault_one_button_feed(void* context, bool level, uint32_t duration) {
    furi_check(context);
    SubGhzProtocolDecoderRenaultOneButton* instance = context;

    uint8_t halves = 0;
    int32_t d = (int32_t)duration;
    if(d >= (int32_t)(RN_TE_US - RN_TOL_US) && d <= (int32_t)(RN_TE_US + RN_TOL_US)) {
        halves = 1;
    } else if(
        d >= (int32_t)(2 * RN_TE_US - 2 * RN_TOL_US) &&
        d <= (int32_t)(2 * RN_TE_US + 2 * RN_TOL_US)) {
        halves = 2;
    }

    if(halves == 0) {
        // burst boundary (gap or long carrier): try to read, then reset
        if(instance->nhalves > 0) {
            rn_read_burst(instance);
        } else {
            rn_reset_soft(instance);
        }
        return;
    }
    for(uint8_t k = 0; k < halves; k++) {
        rn_push_half(instance, level);
        if(instance->decoder.parser_step == RenaultOneButtonDecoderStepReset) break;
    }
}

uint8_t subghz_protocol_decoder_renault_one_button_get_hash_data(void* context) {
    furi_check(context);
    SubGhzProtocolDecoderRenaultOneButton* instance = context;
    uint64_t mix = instance->generic.data ^ instance->generic.data_2;
    return (uint8_t)(mix ^ (mix >> 8) ^ (mix >> 16) ^ (mix >> 24) ^ (mix >> 32) ^ (mix >> 40));
}

SubGhzProtocolStatus subghz_protocol_decoder_renault_one_button_serialize(
    void* context,
    FlipperFormat* flipper_format,
    SubGhzRadioPreset* preset) {
    furi_check(context);
    SubGhzProtocolDecoderRenaultOneButton* instance = context;
    SubGhzProtocolStatus ret =
        subghz_block_generic_serialize(&instance->generic, flipper_format, preset);
    if(ret == SubGhzProtocolStatusOk) {
        uint32_t d2 = (uint32_t)instance->generic.data_2;
        flipper_format_write_uint32(flipper_format, "Data2", &d2, 1);
    }
    return ret;
}

SubGhzProtocolStatus subghz_protocol_decoder_renault_one_button_deserialize(
    void* context,
    FlipperFormat* flipper_format) {
    furi_check(context);
    SubGhzProtocolDecoderRenaultOneButton* instance = context;
    SubGhzProtocolStatus ret = subghz_block_generic_deserialize(&instance->generic, flipper_format);
    if(ret != SubGhzProtocolStatusOk) return ret;
    if(instance->generic.data_count_bit != RN_FRAME_BITS) {
        return SubGhzProtocolStatusErrorValueBitCount;
    }
    uint32_t d2 = 0;
    if(flipper_format_read_uint32(flipper_format, "Data2", &d2, 1)) {
        instance->generic.data_2 = d2;
    }
    rn_parse_fields(&instance->generic);
    return SubGhzProtocolStatusOk;
}

void subghz_protocol_decoder_renault_one_button_get_string(void* context, FuriString* output) {
    furi_check(context);
    SubGhzProtocolDecoderRenaultOneButton* instance = context;
    rn_parse_fields(&instance->generic);
    furi_string_cat_printf(
        output,
        "%s 72bit\r\n"
        "Sn:%06lX Chk:%02X\r\n"
        "Roll:%09llX",
        instance->generic.protocol_name,
        (unsigned long)instance->generic.serial,
        (uint8_t)instance->generic.data_2,
        (unsigned long long)instance->generic.data_3);
}
