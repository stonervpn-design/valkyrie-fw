#include "gate_frame.h"

/* --- Chamberlain / Liftmaster Security+ v1 "code" family ---------------------
 * Reproduces lib/subghz enc_chamberlain_code exactly:
 *   - each data bit -> 4-bit nibble: '0' -> 0b0111, '1' -> 0b0011
 *   - the nibble stream is framed with a constant mask-check per code length
 *   - the wire is a 36-bit zero preamble followed by the framed value, MSB-first
 */
#define CHAMBERLAIN_CODE_BIT_1        0x3ULL /* 0b0011 */
#define CHAMBERLAIN_CODE_BIT_0        0x7ULL /* 0b0111 */
#define CHAMBERLAIN_7_CODE_MASK_CHECK 0x10000001101ULL
#define CHAMBERLAIN_8_CODE_MASK_CHECK 0x1000001001ULL
#define CHAMBERLAIN_9_CODE_MASK_CHECK 0x10000000001ULL
#define CHAMBERLAIN_PREAMBLE_ZEROS    36u

static uint64_t chamb_bit_to_code(uint64_t data, uint8_t size) {
    uint64_t res = 0;
    for(uint8_t i = 0; i < size; i++) {
        /* MSB-first over the data bits */
        uint8_t bit = (uint8_t)((data >> (size - i - 1)) & 1u);
        res = (res << 4) | (bit ? CHAMBERLAIN_CODE_BIT_1 : CHAMBERLAIN_CODE_BIT_0);
    }
    return res;
}

uint32_t gate_frame_chamberlain_space(uint8_t nbits) {
    if(nbits < 7u || nbits > 9u) return 0;
    return 1u << nbits;
}

size_t gate_frame_chamberlain(uint64_t code, uint8_t nbits, uint8_t* out, size_t cap) {
    if(!out) return 0;
    if(nbits < 7u || nbits > 9u) return 0;
    /* ignore any bits above the code width */
    if(nbits < 64u) code &= ((uint64_t)1u << nbits) - 1u;

    uint64_t data = chamb_bit_to_code(code, nbits);
    uint8_t value_bits; /* framed-value width emitted after the preamble */

    switch(nbits) {
    case 7:
        data = ((data >> 4) << 16) | ((data & 0xFULL) << 4) | CHAMBERLAIN_7_CODE_MASK_CHECK;
        value_bits = 44u;
        break;
    case 8:
        data = ((data >> 12) << 16) | ((data & 0xFFULL) << 4) | CHAMBERLAIN_8_CODE_MASK_CHECK;
        value_bits = 40u;
        break;
    default: /* 9 */
        data = (data << 4) | CHAMBERLAIN_9_CODE_MASK_CHECK;
        value_bits = 44u;
        break;
    }

    size_t total = (size_t)CHAMBERLAIN_PREAMBLE_ZEROS + value_bits;
    if(total > GATE_FRAME_MAX_BITS || total > cap) return 0;

    size_t w = 0;
    for(uint8_t i = 0; i < CHAMBERLAIN_PREAMBLE_ZEROS; i++) out[w++] = 0u;
    for(uint8_t i = value_bits; i > 0; i--) out[w++] = (uint8_t)((data >> (i - 1)) & 1u);
    return w;
}

size_t gate_frame_merge(const uint8_t* bits, size_t nbits, uint32_t te, GateRun* out, size_t cap) {
    if(!bits || !out || nbits == 0 || te == 0) return 0;
    size_t w = 0;
    size_t i = 0;
    while(i < nbits) {
        uint8_t b = bits[i] ? 1u : 0u;
        size_t r = 1;
        while(i + r < nbits && (bits[i + r] ? 1u : 0u) == b) r++;
        if(w >= cap) return 0; /* caller's buffer too small: write nothing usable */
        out[w].level = (b != 0u);
        out[w].duration_us = (uint32_t)r * te;
        w++;
        i += r;
    }
    return w;
}

/* --- DIP-switch brute dialer ------------------------------------------------ */

static bool dip_enc_k_ok(GateEncoding enc, uint8_t k) {
    if(enc == GateEncPwm) return k == 2u; /* binary PWM only */
    /* PT2262: binary (k=2) or tri-state (k=3) */
    return (k == 2u) || (k == 3u);
}

uint32_t gate_frame_dip_space(GateEncoding enc, uint8_t k, uint8_t npos) {
    if(npos == 0u || !dip_enc_k_ok(enc, k)) return 0u;

    /* must fit the dialer's run buffer: npos symbols + sync H + sync L */
    uint32_t elems = gate_waveform_elements(enc);
    if((uint32_t)npos * elems + 2u > GATE_FRAME_MAX_BITS) return 0u;

    /* k^npos with overflow + ceiling guard */
    uint32_t space = 1u;
    for(uint8_t i = 0; i < npos; i++) {
        if(space > GATE_FRAME_DIP_SPACE_MAX / k) return 0u; /* would exceed cap */
        space *= k;
    }
    if(space == 0u || space > GATE_FRAME_DIP_SPACE_MAX) return 0u;
    return space;
}

size_t gate_frame_dip_runs(
    GateEncoding enc,
    uint8_t k,
    uint32_t code,
    uint8_t npos,
    uint32_t te_short,
    uint32_t te_long,
    uint16_t sync_mult,
    GateRun* out,
    size_t cap) {
    if(!out || npos == 0u || te_short == 0u || te_long == 0u) return 0;
    if(!dip_enc_k_ok(enc, k)) return 0;
    if(sync_mult == 0u) sync_mult = GATE_FRAME_DIP_SYNC_MULT;

    uint8_t elems = gate_waveform_elements(enc);
    size_t need = (size_t)npos * elems + 2u; /* symbols + sync H + sync L */
    if(need > cap || need > GATE_FRAME_MAX_BITS) return 0;

    /* decode code into base-k digits, most-significant first */
    uint8_t digits[GATE_FRAME_MAX_BITS];
    uint32_t tmp = code;
    for(uint8_t i = npos; i > 0; i--) {
        digits[i - 1] = (uint8_t)(tmp % k);
        tmp /= k;
    }

    size_t w = 0;
    for(uint8_t i = 0; i < npos; i++) {
        uint8_t sym = digits[i]; /* 0,1 (binary) or 0,1,2='F' (tri-state) */
        for(uint8_t s = 0; s < elems; s++) {
            bool level;
            uint32_t dur;
            gate_waveform_element(enc, sym, s, te_short, te_long, &level, &dur);
            out[w].level = level;
            out[w].duration_us = dur;
            w++;
        }
    }
    /* PT2262-style sync bit: narrow high, long inter-frame low */
    out[w].level = true;
    out[w].duration_us = te_short;
    w++;
    out[w].level = false;
    out[w].duration_us = (uint32_t)sync_mult * te_short;
    w++;
    return w;
}

GateDipClassify gate_frame_dip_classify(const uint8_t* symbols, uint8_t nsym) {
    GateDipClassify r = {false, 0};
    if(!symbols || nsym < 2u) return r;

    /* gate_analyze reads the PT2262 sync bit as one trailing short high (0);
     * drop it so an odd stream pairs up cleanly. */
    uint8_t nn = nsym;
    if((nn & 1u) != 0u && symbols[nn - 1u] == 0u) nn--;
    if(nn < 2u || (nn & 1u) != 0u) return r;

    bool saw_f = false;
    for(uint8_t j = 0; j + 1u < nn; j += 2u) {
        uint8_t a = symbols[j] ? 1u : 0u;
        uint8_t b = symbols[j + 1u] ? 1u : 0u;
        if(a == 1u && b == 0u) return r; /* "10" never valid in PT2262 -> not tri-state */
        if(a == 0u && b == 1u) saw_f = true; /* "01" == 'F' */
        /* "00" and "11" are plain 0/1 */
    }
    if(!saw_f) return r; /* no 'F' seen: treat as binary, let caller sweep */
    r.is_tristate = true;
    r.npos = (uint8_t)(nn / 2u);
    return r;
}
