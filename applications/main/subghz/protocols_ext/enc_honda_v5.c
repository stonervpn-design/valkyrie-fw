/* enc_honda_v5.fal : SD encoder for honda_v5 (Valkyrie2.0 2026-12-03).
 *
 * honda_v5.c's decoder is decode-only (the frame's CRC-8 is computed from
 * the data itself, not a secret key -- there's nothing to crack), so a
 * verbatim replay of the captured 17-byte (std, 135-bit) or 21-byte (alt,
 * 168-bit) frame is both legitimate and sufficient. serialize() already
 * writes everything needed to rebuild the exact raw bytes (Serial/Btn/
 * Cnt/CRC/Rolling/Variant/MidHi/MidLo/Ext).
 *
 * Uses the SAME Manchester LUT and transition table as Honda V6
 * (honda_man_lut == hv6_man_table == {0x01,0x91,0x9B,0xFB}), so the same
 * verified state-based encoding rule applies (see enc_honda_v6.c's header
 * comment for the full derivation): from Mid1, bit=0 is one LongHigh
 * pulse, bit=1 is a ShortHigh,ShortLow pair; from Mid0, bit=1 is one
 * LongLow pulse, bit=0 is a ShortLow,ShortHigh pair.
 *
 * The decoder's Reset->Collect transition needs only one short pulse of
 * either level, and -- unlike Honda V6 -- immediately feeds that SAME
 * pulse into the Manchester state machine (no separate non-bit preamble
 * phase). A single ShortLow kickoff resolves to no bit from Mid1 (matches
 * Honda V6's preamble-end trick), so bit 0 of the real frame still starts
 * cleanly from Mid1 via the rule above.
 *
 * Bit layout (std/135): the decoder maps data bit i (i=0..134, in receive
 * order) to position i+1 of a conceptual 136-bit buffer (position 0, the
 * header's always-0 top bit, is never transmitted) built from raw[0..7]=
 * generic.data, raw[8..15]=data_mid (MidHi:MidLo), raw[16]=crc.
 * Bit layout (alt/168): position i maps directly (no +1 offset) to a
 * 168-bit buffer: raw[0..7]=generic.data, raw[8..15]=data_mid,
 * raw[16..19]=data_ext, raw[20]=crc.
 */
#define subghz_protocol_encoder_common_stop enc_honda_v5__subghz_protocol_encoder_common_stop
#define subghz_protocol_encoder_common_yield enc_honda_v5__subghz_protocol_encoder_common_yield
#define subghz_protocol_encoder_honda_v5_alloc enc_honda_v5__subghz_protocol_encoder_honda_v5_alloc
#define subghz_protocol_encoder_honda_v5_deserialize enc_honda_v5__subghz_protocol_encoder_honda_v5_deserialize
#define subghz_protocol_encoder_honda_v5_free enc_honda_v5__subghz_protocol_encoder_honda_v5_free
#define subghz_protocol_honda_v5 enc_honda_v5__subghz_protocol_honda_v5
#include <lib/subghz/encode_plugin.h>
#include <flipper_application/flipper_application.h>
#include <string.h>
#include <lib/subghz/protocols/honda_v5.h>
#include <lib/subghz/blocks/const.h>
#include <lib/subghz/blocks/decoder.h>
#include <lib/subghz/blocks/encoder.h>
#include <lib/subghz/blocks/generic.h>
#include <lib/subghz/blocks/math.h>
#include <lib/subghz/protocols/common.h>

#define HV5_TS         63
#define HV5_TL         126
#define HV5_STD_BITS   135
#define HV5_ALT_BITS   168
#define HV5_GAP        5000
#define HV5_UPLOAD_CAP (1 + HV5_ALT_BITS * 2 + 2)

typedef struct SubGhzProtocolEncoderHondaV5 {
    SubGhzProtocolEncoderBase base;
    SubGhzProtocolBlockEncoder encoder;
    SubGhzBlockGeneric generic;
} SubGhzProtocolEncoderHondaV5;

void* subghz_protocol_encoder_honda_v5_alloc(SubGhzEnvironment* environment) {
    UNUSED(environment);
    SubGhzProtocolEncoderHondaV5* instance = malloc(sizeof(SubGhzProtocolEncoderHondaV5));
    instance->base.protocol = &subghz_protocol_honda_v5;
    instance->generic.protocol_name = instance->base.protocol->name;
    instance->encoder.upload = malloc(HV5_UPLOAD_CAP * sizeof(LevelDuration));
    instance->encoder.is_running = false;
    return instance;
}

void subghz_protocol_encoder_honda_v5_free(void* context) {
    furi_assert(context);
    SubGhzProtocolEncoderHondaV5* instance = context;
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

static size_t honda_v5_emit_bits(
    LevelDuration* upload,
    const uint8_t* raw,
    int nbits,
    int pos_offset) {
    size_t index = 0;
    bool man_mid1 = true;
    bool last_level = false;

    /* Kickoff: short HIGH. Must be HIGH, not LOW -- bit 0's own first pulse
     * below is always LOW (see why below), so a LOW kickoff would merge
     * into it and corrupt bit 0 entirely. */
    upload[index++] = level_duration_make(true, HV5_TS);

    /* honda_v5_timing_type() maps level to Manchester event INVERTED
     * relative to Honda V6/the standard manchester_decoder.c convention
     * (level=true -> event 0/4 here, which the standard table calls
     * ShortLow/LongLow, not ShortHigh/LongHigh) -- confirmed against the
     * real C source and verified by simulation. So this encoder's level
     * choices are the exact opposite of enc_honda_v6.c's for the same
     * state/bit-value rule: from Mid1, bit=0 is one LongHigh event, which
     * here means level=LOW; bit=1 is ShortHigh,ShortLow, which here means
     * LOW,HIGH. Symmetrically from Mid0. */
    for(int i = 0; i < nbits; i++) {
        int pos = i + pos_offset;
        int byte_i = pos / 8;
        int bit_i = 7 - (pos % 8);
        bool v = ((raw[byte_i] >> bit_i) & 1) != 0;

        if(man_mid1) {
            if(!v) {
                upload[index++] = level_duration_make(false, HV5_TL);
                last_level = false;
                man_mid1 = false;
            } else {
                upload[index++] = level_duration_make(false, HV5_TS);
                upload[index++] = level_duration_make(true, HV5_TS);
                last_level = true;
                man_mid1 = true;
            }
        } else {
            if(v) {
                upload[index++] = level_duration_make(true, HV5_TL);
                last_level = true;
                man_mid1 = true;
            } else {
                upload[index++] = level_duration_make(true, HV5_TS);
                upload[index++] = level_duration_make(false, HV5_TS);
                last_level = false;
                man_mid1 = false;
            }
        }
    }

    upload[index++] = level_duration_make(!last_level, HV5_TS);
    upload[index++] = level_duration_make(last_level, HV5_GAP);
    return index;
}

SubGhzProtocolStatus
    subghz_protocol_encoder_honda_v5_deserialize(void* context, FlipperFormat* flipper_format) {
    { /* Valkyrie mismatch protection: reject a .sub whose Protocol != this encoder */
        FuriString* _ff_proto = furi_string_alloc();
        flipper_format_rewind(flipper_format);
        bool _ff_match = flipper_format_read_string(flipper_format, "Protocol", _ff_proto) &&
                         furi_string_equal(_ff_proto, ((SubGhzProtocolEncoderBase*)context)->protocol->name);
        furi_string_free(_ff_proto);
        if(!_ff_match) return SubGhzProtocolStatusError;
    }

    furi_assert(context);
    SubGhzProtocolEncoderHondaV5* instance = context;
    SubGhzProtocolStatus ret = SubGhzProtocolStatusError;

    do {
        flipper_format_rewind(flipper_format);
        ret = subghz_block_generic_deserialize(&instance->generic, flipper_format);
        if(ret != SubGhzProtocolStatusOk) break;

        uint32_t variant = instance->generic.data_count_bit;
        uint32_t crc = 0, mid_hi = 0, mid_lo = 0, ext = 0;
        flipper_format_rewind(flipper_format);
        flipper_format_read_uint32(flipper_format, "CRC", &crc, 1);
        flipper_format_rewind(flipper_format);
        flipper_format_read_uint32(flipper_format, "MidHi", &mid_hi, 1);
        flipper_format_rewind(flipper_format);
        flipper_format_read_uint32(flipper_format, "MidLo", &mid_lo, 1);
        flipper_format_rewind(flipper_format);
        flipper_format_read_uint32(flipper_format, "Ext", &ext, 1);

        uint64_t top = instance->generic.data;
        uint64_t mid = ((uint64_t)mid_hi << 32) | mid_lo;

        uint8_t raw[21] = {0};
        for(int i = 0; i < 8; i++) raw[i] = (uint8_t)((top >> (56 - i * 8)) & 0xFF);
        for(int i = 0; i < 8; i++) raw[8 + i] = (uint8_t)((mid >> (56 - i * 8)) & 0xFF);

        size_t index;
        if(variant == HV5_ALT_BITS) {
            raw[16] = (uint8_t)((ext >> 24) & 0xFF);
            raw[17] = (uint8_t)((ext >> 16) & 0xFF);
            raw[18] = (uint8_t)((ext >> 8) & 0xFF);
            raw[19] = (uint8_t)(ext & 0xFF);
            raw[20] = (uint8_t)crc;
            index = honda_v5_emit_bits(instance->encoder.upload, raw, HV5_ALT_BITS, 0);
        } else if(variant == HV5_STD_BITS) {
            raw[16] = (uint8_t)crc;
            index = honda_v5_emit_bits(instance->encoder.upload, raw, HV5_STD_BITS, 1);
        } else {
            ret = SubGhzProtocolStatusErrorParserBitCount;
            break;
        }

        instance->encoder.size_upload = index;
        instance->encoder.front = 0;
        instance->encoder.repeat = 3;
        instance->encoder.is_running = true;

        ret = SubGhzProtocolStatusOk;
    } while(false);

    return ret;
}

static const SubGhzProtocolEncoder enc_honda_v5_vt = {
    .alloc = subghz_protocol_encoder_honda_v5_alloc,
    .free = subghz_protocol_encoder_honda_v5_free,
    .deserialize = subghz_protocol_encoder_honda_v5_deserialize,
    .stop = subghz_protocol_encoder_common_stop,
    .yield = subghz_protocol_encoder_common_yield,
};

/* Plugin-local protocol object: encoder alloc points base.protocol here. */
const SubGhzProtocol subghz_protocol_honda_v5 = {
    .name = HONDA_V5_PROTOCOL_NAME,
    .type = SubGhzProtocolTypeDynamic,
    .flag = SubGhzProtocolFlag_433 | SubGhzProtocolFlag_315 | SubGhzProtocolFlag_FM |
            SubGhzProtocolFlag_Decodable | SubGhzProtocolFlag_Load | SubGhzProtocolFlag_Save |
            SubGhzProtocolFlag_Send,
    .decoder = NULL,
    .encoder = &enc_honda_v5_vt,
};

static const SubGhzEncodePluginEntry enc_honda_v5_entry = {.name = HONDA_V5_PROTOCOL_NAME, .encoder = &enc_honda_v5_vt};
static const FlipperAppPluginDescriptor enc_honda_v5_descriptor = {.appid = SUBGHZ_ENCODE_PLUGIN_APP_ID, .ep_api_version = SUBGHZ_ENCODE_PLUGIN_API_VERSION, .entry_point = &enc_honda_v5_entry};
const FlipperAppPluginDescriptor* enc_honda_v5_ep(void) { return &enc_honda_v5_descriptor; }
