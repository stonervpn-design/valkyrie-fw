/**
 * OOK transmitter that streams a De Bruijn symbol sequence over the CC1101
 * using the async-TX callback, so only the symbol buffer (k^n + n-1 bytes) is
 * held in RAM, not the full pulse waveform.
 *
 * Each De Bruijn symbol is emitted as a PT2262/Holtek-style symbol built from
 * the base element time `te`:
 *   '0' : H(1te) L(3te) H(1te) L(3te)
 *   '1' : H(3te) L(1te) H(3te) L(1te)
 *   'F' : H(1te) L(3te) H(3te) L(1te)   (tri-state only)
 * After each full pass of the sequence a sync gap of ~31te is inserted and the
 * pass repeats, up to `passes` times.
 */
#pragma once

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#include "gate_waveform.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct GateDebruijnTx GateDebruijnTx;

typedef struct {
    uint32_t frequency; /* Hz, e.g. 433920000 */
    GateEncoding encoding; /* GateEncPwm or GateEncPt2262 */
    uint8_t k; /* 2 (binary) or 3 (tri-state; PT2262 only) */
    uint8_t n; /* code length in symbols */
    uint32_t te_short_us; /* short element time, microseconds */
    uint32_t te_long_us; /* long element time, microseconds */
    uint16_t passes; /* number of full sweeps */
} GateDebruijnTxConfig;

/** Allocate; generates the De Bruijn buffer for (k, n). Returns NULL on error
 * (bad params, or sequence too large for available heap). */
GateDebruijnTx* gate_debruijn_tx_alloc(const GateDebruijnTxConfig* cfg);

void gate_debruijn_tx_free(GateDebruijnTx* tx);

/** Total symbols in one unrolled pass (k^n + n-1). */
size_t gate_debruijn_tx_symbols_per_pass(const GateDebruijnTx* tx);

/** Number of distinct codes covered per pass (k^n). */
size_t gate_debruijn_tx_codes(const GateDebruijnTx* tx);

/** Estimated airtime for all passes, in milliseconds. */
uint32_t gate_debruijn_tx_airtime_ms(const GateDebruijnTx* tx);

/** Begin transmission (non-blocking; runs on the radio DMA). Returns false if
 * the radio could not be started (e.g. TX not allowed on this frequency). */
bool gate_debruijn_tx_start(GateDebruijnTx* tx);

/** True once all passes have completed. */
bool gate_debruijn_tx_is_complete(GateDebruijnTx* tx);

/** Fraction done in [0.0, 1.0], across all passes. */
float gate_debruijn_tx_progress(GateDebruijnTx* tx);

/** Current pass index (1-based) for display. */
uint16_t gate_debruijn_tx_current_pass(GateDebruijnTx* tx);

/** Stop and release the radio (safe to call whether running or not). */
void gate_debruijn_tx_stop(GateDebruijnTx* tx);

#ifdef __cplusplus
}
#endif
