#include "accessid.h"

#define EM_ROW_COUNT 10u
#define EM_COLUMN_COUNT 4u
#define EM_BITS_PER_ROW_COUNT 5u /* 4 data + 1 row parity */

void accessid_em4100_id_to_bytes(uint64_t id40, uint8_t out[ACCESSID_EM4100_DATA_SIZE]) {
    for(int i = 0; i < (int)ACCESSID_EM4100_DATA_SIZE; i++) {
        out[i] = (uint8_t)((id40 >> (8 * (ACCESSID_EM4100_DATA_SIZE - 1 - i))) & 0xFFu);
    }
}

/* Append a nibble (4 data bits MSB-first) plus its even row-parity bit.
 * low_nibble=false -> high nibble (bits 7..4), true -> low nibble (bits 3..0).
 * Mirrors the in-tree lfrfid em4100 encoder. */
static void em4100_write_nibble(bool low_nibble, uint8_t data, uint64_t* frame) {
    uint8_t parity_sum = 0;
    int8_t start = low_nibble ? 0 : 4;
    for(int8_t i = (int8_t)(start + 3); i >= start; i--) {
        parity_sum += (data >> i) & 1u;
        *frame = (*frame << 1) | ((data >> i) & 1u);
    }
    *frame = (*frame << 1) | ((parity_sum % 2u) & 1u);
}

uint64_t accessid_em4100_build_frame(const uint8_t data[ACCESSID_EM4100_DATA_SIZE]) {
    uint64_t frame = 0x1FFu; /* 9-bit header of ones */

    for(uint8_t i = 0; i < ACCESSID_EM4100_DATA_SIZE; i++) {
        em4100_write_nibble(false, data[i], &frame);
        em4100_write_nibble(true, data[i], &frame);
    }

    for(uint8_t c = 0; c < EM_COLUMN_COUNT; c++) {
        uint8_t parity_sum = 0;
        for(uint8_t i = 1; i <= EM_ROW_COUNT; i++) {
            uint8_t parity_bit = (frame >> (i * EM_BITS_PER_ROW_COUNT - 1)) & 1u;
            parity_sum += parity_bit;
        }
        frame = (frame << 1) | ((parity_sum % 2u) & 1u);
    }

    frame = (frame << 1) | 0u; /* stop bit */
    return frame;
}

void accessid_em4100_enc_init(
    AccessidEm4100Enc* enc,
    const uint8_t data[ACCESSID_EM4100_DATA_SIZE],
    uint8_t clock_per_bit) {
    enc->frame = accessid_em4100_build_frame(data);
    enc->index = 0;
    enc->polarity = true;
    enc->half_clocks = clock_per_bit / 2u;
}

void accessid_em4100_enc_yield(AccessidEm4100Enc* enc, bool* out_level, uint32_t* out_duration) {
    bool level = (enc->frame >> (63 - enc->index)) & 1u;
    if(enc->polarity) {
        enc->polarity = false;
    } else {
        level = !level;
        enc->polarity = true;
        enc->index++;
        if(enc->index >= 64) enc->index = 0;
    }
    if(out_level) *out_level = level;
    if(out_duration) *out_duration = enc->half_clocks;
}
