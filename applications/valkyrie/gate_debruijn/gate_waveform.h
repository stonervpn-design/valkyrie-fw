/**
 * Per-symbol OOK waveform shapes for fixed-code remotes. Pure / host-testable.
 *
 * Two encodings cover the common fixed-code gate families:
 *
 *  GateEncPwm (2 elements/symbol, binary only) — CAME, NICE FLO, Holtek,
 *  Ansonic, Linear, most simple OOK remotes:
 *      '0' : H(te_short) L(te_long)
 *      '1' : H(te_long)  L(te_short)
 *
 *  GateEncPt2262 (4 elements/symbol, binary or tri-state) — Princeton PT2262
 *  and compatibles:
 *      '0' : H(te_short) L(te_long)  H(te_short) L(te_long)
 *      '1' : H(te_long)  L(te_short) H(te_long)  L(te_short)
 *      'F' : H(te_short) L(te_long)  H(te_long)  L(te_short)
 */
#pragma once

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    GateEncPwm = 0,
    GateEncPt2262 = 1,
} GateEncoding;

/** Number of level-duration elements per symbol for the encoding (2 or 4). */
uint8_t gate_waveform_elements(GateEncoding enc);

/**
 * Element `sub` (0-based) of `symbol` (0,1 for binary; 2 = 'F' tri-state).
 * Writes the RF level (true = carrier on) and its duration in microseconds.
 * Elements alternate H,L[,H,L]; `sub` must be < gate_waveform_elements(enc).
 */
void gate_waveform_element(
    GateEncoding enc,
    uint8_t symbol,
    uint8_t sub,
    uint32_t te_short_us,
    uint32_t te_long_us,
    bool* out_level,
    uint32_t* out_duration_us);

#ifdef __cplusplus
}
#endif
