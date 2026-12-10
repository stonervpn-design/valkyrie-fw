/**
 * Framed fixed-code builders for the "frame dialer" brute-force mode.
 *
 * Unlike the De Bruijn sweep (which only defeats frame-less sliding-window
 * shift-register receivers using simple PWM / PT2262 symbols), many fixed-code
 * gate/garage systems wrap each code in a fixed preamble + structure + a
 * constant mask the receiver checks per frame. Those cannot be De-Bruijn
 * streamed: every candidate must be sent as a complete, correctly-framed
 * packet. For brands whose code space is small (Chamberlain: 2^7..2^9), dialing
 * every frame is fast and, unlike De Bruijn, is byte-correct by construction.
 *
 * This core is pure and host-testable: it emits a bit array (one wire bit per
 * byte, MSB-first) at a fixed base element time. The TX layer run-length-merges
 * equal adjacent bits into LevelDuration pairs and inserts inter-frame gaps.
 *
 * Ground truth: the in-tree encoder lib/subghz/protocols (enc_* plugins). The
 * Chamberlain builder reproduces enc_chamberlain_code's upload exactly.
 */
#pragma once

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Largest frame bit array a builder may emit. */
#define GATE_FRAME_MAX_BITS 96u

/** Base element time for the Chamberlain / Liftmaster "code" family (us). */
#define GATE_FRAME_CHAMBERLAIN_TE 1000u

/**
 * Supported framed brands for the dialer. The value is the index into the
 * dialer's brand table; names/params live in gate_dialer.
 */
typedef enum {
    GateFrameChamberlain = 0,
} GateFrameKind;

/**
 * Build a Chamberlain / Liftmaster Security+ v1 ("billion code", binary subset)
 * frame as a bit array, matching the in-tree enc_chamberlain_code upload.
 *
 *   code  : nbits-wide data value, MSB first on the wire.
 *   nbits : 7, 8 or 9 (the DIP-switch code length).
 *   out   : receives the frame wire bits (0/1), one per byte.
 *   cap   : capacity of out.
 *
 * Returns the number of wire bits written, or 0 on invalid input / small cap.
 * Each wire bit is one GATE_FRAME_CHAMBERLAIN_TE (1000us) element; the TX layer
 * merges equal adjacent bits (so a '0' data bit -> 0111 -> 1000 low + 3000 high,
 * a '1' data bit -> 0011 -> 2000 low + 2000 high).
 */
size_t gate_frame_chamberlain(uint64_t code, uint8_t nbits, uint8_t* out, size_t cap);

/** Size of the code space for a Chamberlain code length (2^nbits), 0 if bad. */
uint32_t gate_frame_chamberlain_space(uint8_t nbits);

/** One OOK level/duration run after merging equal adjacent wire bits. */
typedef struct {
    bool level; /* true = carrier on (wire bit 1) */
    uint32_t duration_us;
} GateRun;

/**
 * Run-length merge a wire-bit array into OOK level/duration runs at base `te`.
 * A run of `r` equal bits of value `b` becomes {level=(b!=0), duration=r*te}.
 * Writes at most `cap` runs; returns the number written (0 on bad input or if
 * the merged run count exceeds cap). The total airtime equals nbits*te.
 */
size_t gate_frame_merge(const uint8_t* bits, size_t nbits, uint32_t te, GateRun* out, size_t cap);

#ifdef __cplusplus
}
#endif
