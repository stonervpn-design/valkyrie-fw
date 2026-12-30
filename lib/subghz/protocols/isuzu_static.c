// Isuzu FTS truck remote (Isuzu Static) for Valkyrie.
//
// Ported from KAT (BSD-3-Clause) src/protocols/isuzu_static.rs (KAT's own decoder,
// worked out from two recordings of one remote, 433.92 MHz). Static fixed 64-bit
// Manchester frame, no checksum, no sync word. Decoder + in-firmware replay encoder.
//
// Air format (AM / OOK, Manchester): 523 us per half-bit (955 bit/s). "Carrier then
// pause is a 1": bit 1 = HIGH half then LOW half; bit 0 = LOW half then HIGH half.
// A frame is the 64 data bits followed by two 1 bits (the trailing stop ones), i.e.
// 66 Manchester bits. It is sent every ~70 ms while the button is held.
//
// Because OOK idle is LOW, a leading bit-0 half (LOW) merges into the pre-burst idle
// and a trailing stop-1 half (LOW) merges into the post-burst idle; the decoder
// recovers alignment by trying both prepend/append of a LOW half-bit. A burst ends
// on a LOW gap longer than ISUZU_END_GAP.
//
// Frame (bytes, lock example 01 10 01 83 25 0E 81 FF): data = the 64 bits,
// button = byte 4's high nibble ((data>>28)&0xF; 0x2 Lock, 0x4 Unlock).
//
// [ASSUMPTION] KAT's "two identical copies within 200 ms" false-positive gate is
// not reproduced here (Flipper decoders report each valid frame); the 66-bit length
// + Manchester integrity + the two trailing 1 bits are the gate. Inter-copy gap on
// TX set to 6 ms (> ISUZU_END_GAP); device uses ~70 ms.

#include "isuzu_static.h"

#include "../blocks/decoder.h"
#include "../blocks/encoder.h"
#include "../blocks/generic.h"
#include "../blocks/custom_btn.h"

#include <string.h>

#define ISUZU_TE_US      523u
#define ISUZU_DATA_BITS  64u
#define ISUZU_FRAME_BITS 66u // 64 data + 2 stop ones
#define ISUZU_END_GAP_US 1500u
#define ISUZU_IFG_US     6000u
#define ISUZU_REPEAT_COUNT 10u
#define ISUZU_HALF_CAP   168u
#define ISUZU_UPLOAD_CAPACITY 160u
// KAT false-positive gate: a frame is only reported when the *previous* burst held the
// identical 64-bit frame less than this long ago. A real fob repeats the same frame every
// ~70 ms while held; noise, a carrier or a jammer tone decodes once (if at all) and never
// repeats identically, so it is rejected. (KAT isuzu_static.rs COPY_WITHIN_US.)
#define ISUZU_COPY_WITHIN_US 200000u

struct SubGhzProtocolDecoderIsuzuStatic {
    SubGhzProtocolDecoderBase base;
    SubGhzBlockDecoder decoder;
    SubGhzBlockGeneric generic;

    bool halves[ISUZU_HALF_CAP];
    uint16_t nhalves;

    // Duplicate-frame gate state (microsecond clock + last frame seen).
    uint64_t clock;
    uint64_t last_time;
    uint64_t last_data;
    bool have_last;
};

struct SubGhzProtocolEncoderIsuzuStatic {
    SubGhzProtocolEncoderBase base;
    SubGhzProtocolBlockEncoder encoder;
    SubGhzBlockGeneric generic;
};

static void isuzu_reset_soft(SubGhzProtocolDecoderIsuzuStatic* instance);
static void isuzu_parse_fields(SubGhzBlockGeneric* instance);

const SubGhzProtocolDecoder subghz_protocol_isuzu_static_decoder = {
    .alloc = subghz_protocol_decoder_isuzu_static_alloc,
    .free = subghz_protocol_decoder_isuzu_static_free,
    .feed = subghz_protocol_decoder_isuzu_static_feed,
    .reset = subghz_protocol_decoder_isuzu_static_reset,
    .get_hash_data = subghz_protocol_decoder_isuzu_static_get_hash_data,
    .serialize = subghz_protocol_decoder_isuzu_static_serialize,
    .deserialize = subghz_protocol_decoder_isuzu_static_deserialize,
    .get_string = subghz_protocol_decoder_isuzu_static_get_string,
};

const SubGhzProtocolEncoder subghz_protocol_isuzu_static_encoder = {
    .alloc = subghz_protocol_encoder_isuzu_static_alloc,
    .free = subghz_protocol_encoder_isuzu_static_free,
    .deserialize = subghz_protocol_encoder_isuzu_static_deserialize,
    .stop = subghz_protocol_encoder_isuzu_static_stop,
    .yield = subghz_protocol_encoder_isuzu_static_yield,
};

const SubGhzProtocol subghz_protocol_isuzu_static = {
    .name = SUBGHZ_PROTOCOL_ISUZU_STATIC_NAME,
    .type = SubGhzProtocolTypeStatic,
    .flag = SubGhzProtocolFlag_433 | SubGhzProtocolFlag_AM | SubGhzProtocolFlag_Decodable |
            SubGhzProtocolFlag_Load | SubGhzProtocolFlag_Save | SubGhzProtocolFlag_Send,
    .decoder = &subghz_protocol_isuzu_static_decoder,
    .encoder = &subghz_protocol_isuzu_static_encoder,
};

// ---------------------------- helpers ----------------------------

static void isuzu_parse_fields(SubGhzBlockGeneric* instance) {
    instance->btn = (uint8_t)((instance->data >> 28) & 0xF);
    instance->data_count_bit = ISUZU_DATA_BITS;
}

// ---- Custom d-pad button (Lock/Unlock) switching on the TX screen ----
//
// The fob has two buttons: Lock (byte 4 high nibble 0x2, e.g. 25/27) and Unlock
// (0x4, e.g. 41/43). KAT shows byte 4's low nibble carries a per-press toggle in
// bit 1 and bit 0 = 1, while bit 2 tracks the button (set for Lock, clear for
// Unlock). To synthesise the other button from a captured frame we rewrite byte 4
// only: swap the high nibble and bit 2, and keep the captured toggle/low bits, so
// Lock<->Unlock reproduce KAT's observed 25/27 <-> 41/43 pairs. Everything else in
// the 64-bit frame (the fob ID and fixed tail) is preserved from the capture.
// [UNVERIFIED on a real truck: emitting a button that was not itself captured.]

static uint8_t isuzu_nibble_to_custom(uint8_t nib) {
    switch(nib) {
    case 0x2:
        return SUBGHZ_CUSTOM_BTN_UP; // Lock
    case 0x4:
        return SUBGHZ_CUSTOM_BTN_DOWN; // Unlock
    default:
        return 0;
    }
}

static uint8_t isuzu_byte4_for_custom(uint8_t sel, uint8_t cur_b4) {
    uint8_t low = cur_b4 & 0x03u; // keep bit1 (toggle) + bit0
    switch(sel) {
    case SUBGHZ_CUSTOM_BTN_UP:
        return (uint8_t)(0x20u | low | 0x04u); // Lock  -> 0x2(5/7)
    case SUBGHZ_CUSTOM_BTN_DOWN:
        return (uint8_t)(0x40u | low); // Unlock -> 0x4(1/3)
    default:
        return cur_b4;
    }
}

// Apply the active custom-button selection to the 64-bit frame (byte 4 = bits 31..24).
static uint64_t isuzu_apply_custom_btn(uint64_t data) {
    uint8_t orig_nib = (uint8_t)((data >> 28) & 0xF);
    uint8_t orig_custom = isuzu_nibble_to_custom(orig_nib);
    if(orig_custom && subghz_custom_btn_get_original() == 0) {
        subghz_custom_btn_set_original(orig_custom);
    }
    subghz_custom_btn_set_max(2);
    uint8_t sel = (subghz_custom_btn_get() == SUBGHZ_CUSTOM_BTN_OK) ?
                      subghz_custom_btn_get_original() :
                      subghz_custom_btn_get();
    if(sel == 0) return data; // unknown original button: leave the frame unchanged
    uint8_t cur_b4 = (uint8_t)((data >> 24) & 0xFF);
    uint8_t new_b4 = isuzu_byte4_for_custom(sel, cur_b4);
    return (data & ~((uint64_t)0xFF << 24)) | ((uint64_t)new_b4 << 24);
}

// Decode a half-bit array as Manchester from phase 0. On success writes the 64-bit
// data and returns true: requires exactly 66 bits with the two trailing 1 bits.
static bool isuzu_decode_halves(const bool* s, int len, uint64_t* data_out) {
    uint64_t data = 0;
    int nbits = 0;
    bool stop1 = false, stop2 = false;
    for(int i = 0; i + 1 < len; i += 2) {
        bool a = s[i];
        bool b = s[i + 1];
        int bit;
        if(a && !b) {
            bit = 1; // carrier then pause
        } else if(!a && b) {
            bit = 0;
        } else {
            return false; // Manchester violation
        }
        if(nbits < (int)ISUZU_DATA_BITS) {
            data = (data << 1) | (uint64_t)bit;
        } else if(nbits == (int)ISUZU_DATA_BITS) {
            stop1 = bit;
        } else if(nbits == (int)ISUZU_DATA_BITS + 1) {
            stop2 = bit;
        }
        nbits++;
    }
    if(nbits != (int)ISUZU_FRAME_BITS) return false;
    if(!stop1 || !stop2) return false;
    *data_out = data;
    return true;
}

// Try the four alignment candidates (optional leading / trailing LOW half-bit).
static bool isuzu_try_all(const bool* s, int len, uint64_t* data_out) {
    bool tmp[ISUZU_HALF_CAP + 2];
    for(int pre = 0; pre < 2; pre++) {
        for(int post = 0; post < 2; post++) {
            int n = 0;
            if(pre) tmp[n++] = false;
            for(int i = 0; i < len && n < (int)sizeof(tmp); i++) tmp[n++] = s[i];
            if(post && n < (int)sizeof(tmp)) tmp[n++] = false;
            if(isuzu_decode_halves(tmp, n, data_out)) return true;
        }
    }
    return false;
}

// ---------------------------- encoder ----------------------------

static size_t isuzu_emit(LevelDuration* up, size_t i, size_t cap, bool level, uint32_t us) {
    if(i < cap) up[i++] = level_duration_make(level, us);
    return i;
}

static bool isuzu_get_upload(SubGhzProtocolEncoderIsuzuStatic* instance) {
    LevelDuration* up = instance->encoder.upload;
    const size_t cap = ISUZU_UPLOAD_CAPACITY;
    uint64_t data = instance->generic.data;

    // Build the 132 half-bits: 64 data bits (MSB first) + two stop 1 bits.
    bool halves[ISUZU_FRAME_BITS * 2];
    int h = 0;
    for(int b = (int)ISUZU_DATA_BITS - 1; b >= 0; b--) {
        bool bit = (data >> b) & 1;
        if(bit) {
            halves[h++] = true;
            halves[h++] = false;
        } else {
            halves[h++] = false;
            halves[h++] = true;
        }
    }
    for(int k = 0; k < 2; k++) { // two stop 1 bits
        halves[h++] = true;
        halves[h++] = false;
    }

    // Merge consecutive equal half-bits into runs of count*TE.
    size_t i = 0;
    int j = 0;
    while(j < h) {
        bool lvl = halves[j];
        int run = 1;
        while(j + run < h && halves[j + run] == lvl) run++;
        i = isuzu_emit(up, i, cap, lvl, ISUZU_TE_US * (uint32_t)run);
        j += run;
    }
    // Inter-copy gap (also provides the trailing LOW half of the last stop bit).
    i = isuzu_emit(up, i, cap, false, ISUZU_IFG_US);

    instance->encoder.size_upload = i;
    return i > 0 && i < cap;
}

void* subghz_protocol_encoder_isuzu_static_alloc(SubGhzEnvironment* environment) {
    UNUSED(environment);
    SubGhzProtocolEncoderIsuzuStatic* instance = malloc(sizeof(SubGhzProtocolEncoderIsuzuStatic));
    memset(instance, 0, sizeof(SubGhzProtocolEncoderIsuzuStatic));
    instance->base.protocol = &subghz_protocol_isuzu_static;
    instance->generic.protocol_name = instance->base.protocol->name;
    instance->encoder.repeat = ISUZU_REPEAT_COUNT;
    instance->encoder.size_upload = ISUZU_UPLOAD_CAPACITY;
    instance->encoder.upload = malloc(instance->encoder.size_upload * sizeof(LevelDuration));
    instance->encoder.is_running = false;
    return instance;
}

void subghz_protocol_encoder_isuzu_static_free(void* context) {
    furi_check(context);
    SubGhzProtocolEncoderIsuzuStatic* instance = context;
    free(instance->encoder.upload);
    free(instance);
}

SubGhzProtocolStatus
    subghz_protocol_encoder_isuzu_static_deserialize(void* context, FlipperFormat* flipper_format) {
    furi_check(context);
    SubGhzProtocolEncoderIsuzuStatic* instance = context;
    SubGhzProtocolStatus ret = subghz_block_generic_deserialize(&instance->generic, flipper_format);
    if(ret != SubGhzProtocolStatusOk) return ret;
    if(instance->generic.data_count_bit != ISUZU_DATA_BITS) {
        return SubGhzProtocolStatusErrorValueBitCount;
    }
    // Re-encode for the d-pad-selected button (Lock/Unlock) before building the upload.
    instance->generic.data = isuzu_apply_custom_btn(instance->generic.data);
    isuzu_parse_fields(&instance->generic);
    flipper_format_read_uint32(flipper_format, "Repeat", (uint32_t*)&instance->encoder.repeat, 1);
    instance->encoder.front = 0;
    if(!isuzu_get_upload(instance)) return SubGhzProtocolStatusErrorEncoderGetUpload;
    instance->encoder.is_running = true;
    return SubGhzProtocolStatusOk;
}

void subghz_protocol_encoder_isuzu_static_stop(void* context) {
    SubGhzProtocolEncoderIsuzuStatic* instance = context;
    instance->encoder.is_running = false;
    instance->encoder.front = 0;
}

LevelDuration subghz_protocol_encoder_isuzu_static_yield(void* context) {
    SubGhzProtocolEncoderIsuzuStatic* instance = context;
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

void* subghz_protocol_decoder_isuzu_static_alloc(SubGhzEnvironment* environment) {
    UNUSED(environment);
    SubGhzProtocolDecoderIsuzuStatic* instance = malloc(sizeof(SubGhzProtocolDecoderIsuzuStatic));
    memset(instance, 0, sizeof(SubGhzProtocolDecoderIsuzuStatic));
    instance->base.protocol = &subghz_protocol_isuzu_static;
    instance->generic.protocol_name = instance->base.protocol->name;
    isuzu_reset_soft(instance);
    return instance;
}

void subghz_protocol_decoder_isuzu_static_free(void* context) {
    furi_check(context);
    free(context);
}

static void isuzu_reset_soft(SubGhzProtocolDecoderIsuzuStatic* instance) {
    instance->nhalves = 0;
}

void subghz_protocol_decoder_isuzu_static_reset(void* context) {
    furi_check(context);
    SubGhzProtocolDecoderIsuzuStatic* instance = context;
    isuzu_reset_soft(instance);
    instance->clock = 0;
    instance->last_time = 0;
    instance->last_data = 0;
    instance->have_last = false;
}

static void isuzu_push_halves(SubGhzProtocolDecoderIsuzuStatic* instance, bool level, int n) {
    for(int k = 0; k < n; k++) {
        if(instance->nhalves < ISUZU_HALF_CAP) {
            instance->halves[instance->nhalves++] = level;
        }
    }
}

static void isuzu_finalize(SubGhzProtocolDecoderIsuzuStatic* instance) {
    uint64_t data = 0;
    if(instance->nhalves >= (int)ISUZU_FRAME_BITS * 2 - 2 &&
       isuzu_try_all(instance->halves, instance->nhalves, &data)) {
        // Only report when the previous burst held the identical frame < 200 ms ago.
        bool is_copy = instance->have_last && instance->last_data == data &&
                       (instance->clock - instance->last_time) < ISUZU_COPY_WITHIN_US;
        instance->last_data = data;
        instance->last_time = instance->clock;
        instance->have_last = true;

        if(is_copy) {
            instance->generic.data = data;
            instance->generic.data_count_bit = ISUZU_DATA_BITS;
            isuzu_parse_fields(&instance->generic);
            instance->decoder.decode_data = data;
            instance->decoder.decode_count_bit = ISUZU_DATA_BITS;
            if(instance->base.callback) {
                instance->base.callback(&instance->base, instance->base.context);
            }
        }
    }
    instance->nhalves = 0;
}

void subghz_protocol_decoder_isuzu_static_feed(void* context, bool level, uint32_t duration) {
    furi_check(context);
    SubGhzProtocolDecoderIsuzuStatic* instance = context;

    if(level) {
        int n = (int)((duration + ISUZU_TE_US / 2u) / ISUZU_TE_US);
        if(n < 1) n = 1;
        if(n > 4) n = 4;
        isuzu_push_halves(instance, true, n);
    } else {
        if(duration > ISUZU_END_GAP_US) {
            isuzu_finalize(instance);
        } else if(instance->nhalves > 0) {
            // LOW within an active burst
            int n = (int)((duration + ISUZU_TE_US / 2u) / ISUZU_TE_US);
            if(n < 1) n = 1;
            if(n > 4) n = 4;
            isuzu_push_halves(instance, false, n);
        }
    }

    instance->decoder.te_last = duration;
    instance->clock += (uint64_t)duration;
}

uint8_t subghz_protocol_decoder_isuzu_static_get_hash_data(void* context) {
    furi_check(context);
    SubGhzProtocolDecoderIsuzuStatic* instance = context;
    uint64_t mix = instance->generic.data;
    return (uint8_t)(mix ^ (mix >> 8) ^ (mix >> 16) ^ (mix >> 24) ^ (mix >> 32) ^ (mix >> 40) ^
                     (mix >> 48) ^ (mix >> 56));
}

SubGhzProtocolStatus subghz_protocol_decoder_isuzu_static_serialize(
    void* context,
    FlipperFormat* flipper_format,
    SubGhzRadioPreset* preset) {
    furi_check(context);
    SubGhzProtocolDecoderIsuzuStatic* instance = context;
    return subghz_block_generic_serialize(&instance->generic, flipper_format, preset);
}

SubGhzProtocolStatus
    subghz_protocol_decoder_isuzu_static_deserialize(void* context, FlipperFormat* flipper_format) {
    furi_check(context);
    SubGhzProtocolDecoderIsuzuStatic* instance = context;
    SubGhzProtocolStatus ret = subghz_block_generic_deserialize(&instance->generic, flipper_format);
    if(ret == SubGhzProtocolStatusOk) {
        if(instance->generic.data_count_bit == ISUZU_DATA_BITS) {
            // Reflect the d-pad-selected button so the TX screen shows Lock/Unlock.
            instance->generic.data = isuzu_apply_custom_btn(instance->generic.data);
            isuzu_parse_fields(&instance->generic);
        } else {
            ret = SubGhzProtocolStatusErrorValueBitCount;
        }
    }
    return ret;
}

void subghz_protocol_decoder_isuzu_static_get_string(void* context, FuriString* output) {
    furi_check(context);
    SubGhzProtocolDecoderIsuzuStatic* instance = context;
    isuzu_parse_fields(&instance->generic);

    const char* btn_name;
    switch(instance->generic.btn) {
    case 0x2:
        btn_name = "Lock";
        break;
    case 0x4:
        btn_name = "Unlock";
        break;
    default:
        btn_name = "?";
        break;
    }

    // Btn in [brackets] so the TX screen (txsc_btn_label) extracts the button name.
    furi_string_cat_printf(
        output,
        "%s 64bit\r\n"
        "Data:%08lX%08lX\r\n"
        "Btn:[%s]",
        instance->generic.protocol_name,
        (unsigned long)(instance->generic.data >> 32),
        (unsigned long)(instance->generic.data & 0xFFFFFFFF),
        btn_name);
}
