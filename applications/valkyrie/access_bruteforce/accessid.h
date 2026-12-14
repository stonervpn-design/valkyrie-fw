/**
 * Access-card ID encoding + sweep, pure / host-testable.
 *
 * EM4100 (125 kHz) is the first supported format: a 40-bit ID (5 bytes) is
 * framed into the 64-bit EM4100 word (9-bit header, 10 nibbles each with an even
 * row-parity bit, 4 column-parity bits, stop bit) and emitted Manchester-encoded
 * at RF/clock_per_bit. The frame build and Manchester emission mirror the proven
 * in-tree lfrfid EM4100 encoder exactly so a real reader accepts it.
 */
#pragma once

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ACCESSID_EM4100_DATA_SIZE 5u /* 40-bit ID */
#define ACCESSID_EM4100_CLOCK 64u /* RF/64, standard */

/** Pack a 40-bit ID into 5 big-endian bytes (high byte first). */
void accessid_em4100_id_to_bytes(uint64_t id40, uint8_t out[ACCESSID_EM4100_DATA_SIZE]);

/** Build the 64-bit EM4100 frame word from the 5 data bytes. */
uint64_t accessid_em4100_build_frame(const uint8_t data[ACCESSID_EM4100_DATA_SIZE]);

/** Stateful Manchester emitter for the emulate DMA feed. */
typedef struct {
    uint64_t frame;
    uint8_t index; /* 0..63 current bit */
    bool polarity; /* true = emit first half, false = second half */
    uint32_t half_clocks; /* clock_per_bit/2 */
} AccessidEm4100Enc;

void accessid_em4100_enc_init(
    AccessidEm4100Enc* enc,
    const uint8_t data[ACCESSID_EM4100_DATA_SIZE],
    uint8_t clock_per_bit);

/** Yield the next half-bit (Manchester). duration is in carrier clocks. */
void accessid_em4100_enc_yield(AccessidEm4100Enc* enc, bool* out_level, uint32_t* out_duration);

/* ---- HID Prox H10301 (26-bit Wiegand, FSK2a RF/50) ----
 * The 96-bit encoded frame and the FSK emission are byte-identical to the proven
 * in-tree lfrfid protocol_h10301 encoder + fsk_osc(8,10,50), so a real HID reader
 * accepts it. data = facility (8-bit) + card (16-bit). */
#define ACCESSID_HID_H10301_U32 3u /* 96-bit encoded frame */
#define ACCESSID_HID_BIT_COUNT 96u

/** Build the 96-bit H10301 FSK frame (preamble + guards + even/odd parity + 24 data
 *  bits) from facility and card. Pure; mirrors protocol_h10301_encode exactly. */
void accessid_hid_h10301_encode(
    uint8_t facility,
    uint16_t card,
    uint32_t out[ACCESSID_HID_H10301_U32]);

/** Stateful FSK half-pulse emitter for the emulate DMA feed (fsk_osc 8/10, phase 50). */
typedef struct {
    uint32_t frame[ACCESSID_HID_H10301_U32];
    uint16_t bit_index; /* 0..95 */
    int32_t phase; /* fsk oscillator phase accumulator */
    uint32_t pulse; /* pending second half (0 = emit first half next) */
} AccessidHidEnc;

void accessid_hid_enc_init(AccessidHidEnc* enc, uint8_t facility, uint16_t card);

/** Yield one FSK half-pulse. *frame_done is set true at the instant a full 96-bit
 *  frame has just completed (for sweep advance). */
void accessid_hid_enc_yield(
    AccessidHidEnc* enc,
    bool* out_level,
    uint32_t* out_duration,
    bool* frame_done);

#ifdef __cplusplus
}
#endif
