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

/* ---- HID Prox H10301 ---- */

#define HID_BIT_WORD 32u
#define HID_FSK_FREQ_LOW 8
#define HID_FSK_FREQ_HI 10
#define HID_FSK_PHASE_MAX 50

/* Set bit `pos` (MSB-first within each 32-bit word) of the 3-word frame. */
static void hid_write_raw_bit(bool bit, uint8_t pos, uint32_t* card_data) {
    if(bit) {
        card_data[pos / HID_BIT_WORD] |= 1UL << (HID_BIT_WORD - (pos % HID_BIT_WORD) - 1);
    } else {
        card_data[pos / HID_BIT_WORD] &= ~(1UL << (HID_BIT_WORD - (pos % HID_BIT_WORD) - 1));
    }
}

/* FSK biphase pair: bit then its complement (mirrors protocol_h10301 write_bit). */
static void hid_write_bit(bool bit, uint8_t pos, uint32_t* card_data) {
    hid_write_raw_bit(bit, pos + 0, card_data);
    hid_write_raw_bit(!bit, pos + 1, card_data);
}

void accessid_hid_h10301_encode(uint8_t facility, uint16_t card, uint32_t out[ACCESSID_HID_H10301_U32]) {
    uint32_t card_data[3] = {0, 0, 0};
    uint32_t fc_cn = ((uint32_t)facility << 16) | (uint32_t)card; /* 24-bit payload */

    uint8_t even_parity_sum = 0;
    for(int8_t i = 12; i < 24; i++)
        if(((fc_cn >> i) & 1) == 1) even_parity_sum++;

    uint8_t odd_parity_sum = 1;
    for(int8_t i = 0; i < 12; i++)
        if(((fc_cn >> i) & 1) == 1) odd_parity_sum++;

    /* preamble 0x1D (8 raw bits) */
    hid_write_raw_bit(0, 0, card_data);
    hid_write_raw_bit(0, 1, card_data);
    hid_write_raw_bit(0, 2, card_data);
    hid_write_raw_bit(1, 3, card_data);
    hid_write_raw_bit(1, 4, card_data);
    hid_write_raw_bit(1, 5, card_data);
    hid_write_raw_bit(0, 6, card_data);
    hid_write_raw_bit(1, 7, card_data);

    /* leading guard/field-length bits */
    hid_write_bit(0, 8, card_data);
    hid_write_bit(0, 10, card_data);
    hid_write_bit(0, 12, card_data);
    hid_write_bit(0, 14, card_data);
    hid_write_bit(0, 16, card_data);
    hid_write_bit(0, 18, card_data);
    hid_write_bit(1, 20, card_data);

    hid_write_bit(0, 22, card_data);
    hid_write_bit(0, 24, card_data);
    hid_write_bit(0, 26, card_data);
    hid_write_bit(0, 28, card_data);
    hid_write_bit(0, 30, card_data);
    hid_write_bit(0, 32, card_data);
    hid_write_bit(0, 34, card_data);
    hid_write_bit(0, 36, card_data);
    hid_write_bit(0, 38, card_data);
    hid_write_bit(0, 40, card_data);
    hid_write_bit(1, 42, card_data);

    hid_write_bit((even_parity_sum % 2), 44, card_data);
    for(uint8_t i = 0; i < 24; i++)
        hid_write_bit((fc_cn >> (23 - i)) & 1, 46 + (i * 2), card_data);
    hid_write_bit((odd_parity_sum % 2), 94, card_data);

    out[0] = card_data[0];
    out[1] = card_data[1];
    out[2] = card_data[2];
}

void accessid_hid_enc_init(AccessidHidEnc* enc, uint8_t facility, uint16_t card) {
    accessid_hid_h10301_encode(facility, card, enc->frame);
    enc->bit_index = 0;
    enc->phase = 0;
    enc->pulse = 0;
}

void accessid_hid_enc_yield(
    AccessidHidEnc* enc,
    bool* out_level,
    uint32_t* out_duration,
    bool* frame_done) {
    bool level;
    uint32_t duration;
    bool done = false;

    if(enc->pulse == 0) {
        uint8_t bit =
            (enc->frame[enc->bit_index / HID_BIT_WORD] >>
             ((HID_BIT_WORD - 1) - (enc->bit_index % HID_BIT_WORD))) &
            1u;

        /* fsk_osc_next(freq[bit]) */
        uint32_t period = bit ? HID_FSK_FREQ_HI : HID_FSK_FREQ_LOW;
        enc->phase += (int32_t)period;
        bool advance = false;
        if(enc->phase > HID_FSK_PHASE_MAX) {
            advance = true;
            enc->phase -= HID_FSK_PHASE_MAX;
        }
        if(advance) {
            enc->bit_index++;
            if(enc->bit_index >= ACCESSID_HID_BIT_COUNT) {
                enc->bit_index = 0;
                done = true;
            }
        }
        duration = period / 2u;
        enc->pulse = duration;
        level = true;
    } else {
        duration = enc->pulse;
        enc->pulse = 0;
        level = false;
    }

    if(out_level) *out_level = level;
    if(out_duration) *out_duration = duration;
    if(frame_done) *frame_done = done;
}
