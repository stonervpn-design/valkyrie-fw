/**
 * Frame-dialer TX for framed fixed-code gate/garage systems.
 *
 * Where the De Bruijn sweeper defeats frame-less sliding-window receivers, the
 * dialer handles receivers that require a complete, correctly-framed packet per
 * code (fixed preamble + structure + mask the receiver checks). It enumerates
 * the whole code space and transmits each candidate as a real frame (built by
 * gate_frame, reversed from the in-tree encoder), repeated a few times, for one
 * or more passes. Only practical for small code spaces (Chamberlain 2^7..2^9).
 */
#pragma once

#include "gate_frame.h"
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint32_t frequency;
    GateFrameKind kind;
    uint8_t nbits; /* code length (7/8/9 for Chamberlain) */
    uint8_t repeats; /* frames transmitted per code (>=1) */
    uint16_t passes; /* number of full sweeps of the code space */

    /* GateFrameDip only (DIP-switch brute): */
    GateEncoding enc; /* GateEncPwm (binary) or GateEncPt2262 (tri-state) */
    uint8_t k; /* 2 (binary) or 3 (tri-state PT2262) */
    uint8_t npos; /* number of DIP positions (symbols) */
    uint32_t te_short; /* symbol short element, us */
    uint32_t te_long; /* symbol long element, us */
    uint16_t sync_mult; /* trailing low = sync_mult*te_short (0 => default) */
} GateDialerTxConfig;

typedef struct GateDialerTx GateDialerTx;

/** Allocate; validates kind/nbits/freq. NULL on bad config. */
GateDialerTx* gate_dialer_tx_alloc(const GateDialerTxConfig* cfg);
void gate_dialer_tx_free(GateDialerTx* tx);

/** Number of codes in the space (2^nbits). */
uint32_t gate_dialer_tx_codes(const GateDialerTx* tx);
/** Estimated total airtime for all passes, milliseconds. */
uint32_t gate_dialer_tx_airtime_ms(const GateDialerTx* tx);

bool gate_dialer_tx_start(GateDialerTx* tx);
void gate_dialer_tx_stop(GateDialerTx* tx);
bool gate_dialer_tx_is_complete(GateDialerTx* tx);
float gate_dialer_tx_progress(GateDialerTx* tx);
/** Current pass number, 1..passes. */
uint16_t gate_dialer_tx_current_pass(GateDialerTx* tx);
/** Current code index reached within the active pass, 0..codes. */
uint32_t gate_dialer_tx_current_code(GateDialerTx* tx);

#ifdef __cplusplus
}
#endif
