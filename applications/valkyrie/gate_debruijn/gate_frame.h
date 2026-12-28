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

#include "gate_waveform.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Largest frame bit array a builder may emit. */
#define GATE_FRAME_MAX_BITS 96u

/** Base element time for the Chamberlain / Liftmaster "code" family (us). */
#define GATE_FRAME_CHAMBERLAIN_TE 1000u

/** Default trailing inter-frame low, in multiples of te_short, for the DIP
 * dialer. Matches a real PT2260/PT2262 word gap (~30x te_short, within the
 * 15..72 guard window Princeton receivers accept). */
#define GATE_FRAME_DIP_SYNC_MULT 31u

/** Hard ceiling on the DIP brute code space (k^npos). 3^11 = 177147 fits;
 * 3^12 = 531441 does not. Keeps a sweep bounded to a few hours at most. */
#define GATE_FRAME_DIP_SPACE_MAX 300000u

/**
 * Supported framed brands for the dialer. The value is the index into the
 * dialer's brand table; names/params live in gate_dialer.
 */
typedef enum {
    GateFrameChamberlain = 0,
    GateFrameDip = 1,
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

/* --- DIP-switch brute dialer ------------------------------------------------
 * Enumerate the full code space of a classic DIP-switch remote and transmit
 * each candidate as a complete, correctly-framed OOK packet.
 *
 * Binary families (CAME/NICE FLO/Holtek HT12, k=2) and tri-state Princeton
 * PT2262/PT2260 families (k=3: switch positions are '+','0','open', encoded
 * 1/0/F) are both covered. Each DIP position becomes one symbol (gate_waveform
 * GateEncPwm for binary, GateEncPt2262 for tri-state), MSB-first, followed by a
 * PT2262-style sync bit: H(te_short) L(sync_mult * te_short). Receivers that
 * require a framed, repeated packet (which the De Bruijn sweep cannot provide)
 * latch on these.
 */

/** Size of the DIP code space (k^npos), or 0 if invalid / above
 * GATE_FRAME_DIP_SPACE_MAX, or if npos is too large for the run buffer. */
uint32_t gate_frame_dip_space(GateEncoding enc, uint8_t k, uint8_t npos);

/**
 * Build the OOK runs for one DIP candidate.
 *   enc        : GateEncPwm (binary, k=2) or GateEncPt2262 (tri-state, k=3).
 *   k          : alphabet size (2 or 3). Must match enc (PWM=2, PT2262=2 or 3).
 *   code       : candidate index in 0..k^npos-1, interpreted base-k, MSB-first.
 *   npos       : number of DIP positions (symbols).
 *   te_short/te_long : symbol element times (us).
 *   sync_mult  : trailing low = sync_mult * te_short (0 => GATE_FRAME_DIP_SYNC_MULT).
 *   out, cap   : receives the runs; cap is the number of GateRun available.
 * Returns the run count, or 0 on invalid input / insufficient cap.
 */
size_t gate_frame_dip_runs(
    GateEncoding enc,
    uint8_t k,
    uint32_t code,
    uint8_t npos,
    uint32_t te_short,
    uint32_t te_long,
    uint16_t sync_mult,
    GateRun* out,
    size_t cap);

/* --- analyzer helper: tri-state classification ------------------------------
 * gate_analyze decodes a PT2262 capture highs-only, yielding 2 bits per symbol
 * (0->"00", 1->"11", F->"01"). This inspects that decoded bit stream and, if it
 * pairs up cleanly into valid Princeton trits, reports it as tri-state so the
 * caller can offer the DIP dialer (k=3) instead of the binary sweep.
 */
typedef struct {
    bool is_tristate; /* true: looks like PT2262 tri-state (pairs in {00,11,01}, >=1 '01') */
    uint8_t npos; /* DIP positions = decoded_bits / 2 when is_tristate */
} GateDipClassify;

/** Classify a highs-only decoded symbol stream (symbols are 0/1). */
GateDipClassify gate_frame_dip_classify(const uint8_t* symbols, uint8_t nsym);

#ifdef __cplusplus
}
#endif
