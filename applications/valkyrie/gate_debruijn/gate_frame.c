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
