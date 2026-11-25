/**
 * De Bruijn sequence generator for fixed-code brute forcing.
 *
 * A De Bruijn sequence B(k, n) is a cyclic sequence over an alphabet of size k
 * in which every possible length-n string appears exactly once as a (cyclic)
 * substring. For brute forcing a fixed-code receiver that re-evaluates its
 * shift register on every incoming symbol, transmitting B(k, n) followed by the
 * first (n-1) symbols again ("unrolled") presents every one of the k^n codes
 * with only k^n + (n-1) symbols transmitted, instead of n * k^n for naive
 * frame-by-frame dialing.
 *
 * This core is pure and host-testable: no furi / HAL dependencies.
 */
#pragma once

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Longest code length supported in buffered mode (k^n must stay sane). */
#define DEBRUIJN_MAX_N 16u
/** Smallest useful code length. */
#define DEBRUIJN_MIN_N 2u
/** Supported alphabet sizes: 2 (binary) or 3 (tri-state 0/1/F). */
#define DEBRUIJN_MIN_K 2u
#define DEBRUIJN_MAX_K 3u

/**
 * Number of symbols the *core* (non-unrolled, cyclic) sequence contains: k^n.
 * Returns 0 if k/n are out of range or k^n would overflow a size_t.
 */
size_t debruijn_core_len(uint8_t k, uint8_t n);

/**
 * Number of symbols when unrolled for linear transmission: k^n + (n - 1).
 * Returns 0 on invalid input.
 */
size_t debruijn_unrolled_len(uint8_t k, uint8_t n);

/**
 * Generate the De Bruijn sequence B(k, n) into `out`, one symbol (0..k-1) per
 * byte. If `unroll` is true the first (n-1) symbols are appended so the buffer
 * can be transmitted straight through and still present every cyclic window.
 *
 * Returns the number of symbols written, or 0 on invalid input or if
 * `out_cap` is too small (nothing is written in that case).
 */
size_t debruijn_generate(uint8_t k, uint8_t n, bool unroll, uint8_t* out, size_t out_cap);

#ifdef __cplusplus
}
#endif
