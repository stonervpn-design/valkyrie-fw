#pragma once
#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

// Full 48-bit reversal (bit i <-> bit 47-i) of a 6-byte big-endian key.
// Converts a standard (pm3/ht2crack) Hitag2 key to the Fiat V1 RKE cipher's
// bit order and back (it is its own inverse). Port of valkyrie-apk
// KeyConvert.pm3Hitag2ToFiat. in6 and out6 may not alias.
void chameleon_hitag2_brev48(const uint8_t in6[6], uint8_t out6[6]);

// Extract the candidate 48-bit Hitag2 key from an 8-page (32-byte) dump:
// page4 (KEYLOW, 4 bytes) ++ page5[0..1] (KEYHIGH, 2 bytes), big-endian.
// Port of valkyrie-apk hitag2KeyFromPages. Returns false if pages is NULL.
bool chameleon_hitag2_key_from_pages(const uint8_t pages[32], uint8_t out_key6[6]);

#ifdef __cplusplus
}
#endif
