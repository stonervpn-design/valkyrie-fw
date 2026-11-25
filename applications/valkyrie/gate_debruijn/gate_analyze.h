/**
 * Fixed-code OOK analyzer (pure / host-testable).
 *
 * Consumes a captured OOK pulse train (alternating RF on/off with durations in
 * microseconds) from one key press and infers the remote's parameters:
 *   - te_short / te_long base timings,
 *   - encoding (PWM 2-element or PT2262 4-element),
 *   - alphabet size k (2 binary, 3 tri-state),
 *   - code length N and the decoded symbols.
 *
 * Fixed-vs-rolling is decided one level up by comparing the decoded symbols of
 * several presses: identical => fixed, differing => rolling.
 *
 * No furi / HAL dependency: the RX layer converts hardware captures to GatePulse.
 */
#pragma once

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#include "gate_waveform.h"

#ifdef __cplusplus
extern "C" {
#endif

#define GATE_ANALYZE_MAX_SYMBOLS 64u

typedef struct {
    bool level; /* true = carrier on (high) */
    uint32_t duration; /* microseconds */
} GatePulse;

typedef struct {
    bool valid;
    GateEncoding encoding;
    uint8_t k; /* 2 or 3 */
    uint32_t te_short; /* inferred, us */
    uint32_t te_long; /* inferred, us */
    uint8_t n; /* decoded symbol count */
    uint8_t symbols[GATE_ANALYZE_MAX_SYMBOLS]; /* 0,1 (and 2='F' for PT2262) */
} GateAnalysis;

/**
 * Analyze one captured frame. Returns true and fills `out` if a consistent
 * fixed-code frame was decoded; false otherwise. The analyzer locates the first
 * clean frame (bounded by the long inter-frame gap) within the capture.
 */
bool gate_analyze(const GatePulse* pulses, size_t count, GateAnalysis* out);

/** Compare two analyses' decoded symbols. True if same encoding/k/n and symbols. */
bool gate_analysis_codes_equal(const GateAnalysis* a, const GateAnalysis* b);

/**
 * Index where the next frame begins after `from` (i.e. the first high pulse
 * following the next inter-frame gap). Returns `count` if there is no further
 * frame. Lets a caller analyze several presses to decide fixed vs rolling.
 */
size_t gate_next_frame_start(const GatePulse* pulses, size_t count, size_t from);

#ifdef __cplusplus
}
#endif
