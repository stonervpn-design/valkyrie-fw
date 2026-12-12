#include "chameleon_keyconvert.h"

void chameleon_hitag2_brev48(const uint8_t in6[6], uint8_t out6[6]) {
    uint64_t x = 0;
    for(int i = 0; i < 6; i++) {
        x = (x << 8) | in6[i];
    }
    uint64_t r = 0;
    for(int i = 0; i < 48; i++) {
        r = (r << 1) | ((x >> i) & 1ULL);
    }
    for(int i = 0; i < 6; i++) {
        out6[i] = (uint8_t)((r >> (8 * (5 - i))) & 0xFF);
    }
}

bool chameleon_hitag2_key_from_pages(const uint8_t pages[32], uint8_t out_key6[6]) {
    if(!pages || !out_key6) return false;
    // page4 at offset 16 (4 bytes) ++ page5 at offset 20 (first 2 bytes)
    out_key6[0] = pages[16];
    out_key6[1] = pages[17];
    out_key6[2] = pages[18];
    out_key6[3] = pages[19];
    out_key6[4] = pages[20];
    out_key6[5] = pages[21];
    return true;
}
