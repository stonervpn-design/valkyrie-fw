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

#ifdef __cplusplus
}
#endif
