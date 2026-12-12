// Host test for the Hitag2->Fiat key port. Vectors mirror the valkyrie-apk
// KeyConvertTest.kt (brev48 from keeloq-crack/fiat_v1_crack.py) and the APK
// hitag2KeyFromPages (key = page4[0..3] ++ page5[0..1]).
#include "../../applications/main/nfc/helpers/chameleon_ble/chameleon_keyconvert.h"
#include <stdio.h>
#include <string.h>

static int fails = 0;
static void expect6(const char* name, const uint8_t got[6], const uint8_t want[6]) {
    if(memcmp(got, want, 6) != 0) {
        fails++;
        printf("FAIL %s: got %02X%02X%02X%02X%02X%02X want %02X%02X%02X%02X%02X%02X\n",
               name, got[0], got[1], got[2], got[3], got[4], got[5],
               want[0], want[1], want[2], want[3], want[4], want[5]);
    } else {
        printf("ok   %s\n", name);
    }
}

int main(void) {
    uint8_t out[6];

    // brev48 known vectors (KeyConvertTest.reversesKnownVectors)
    chameleon_hitag2_brev48((uint8_t[]){0x01,0x23,0x45,0x67,0x89,0xAB}, out);
    expect6("brev48 0123456789AB", out, (uint8_t[]){0xD5,0x91,0xE6,0xA2,0xC4,0x80});
    chameleon_hitag2_brev48((uint8_t[]){0x75,0xE1,0xD6,0x28,0x00,0xFF}, out);
    expect6("brev48 75E1D62800FF", out, (uint8_t[]){0xFF,0x00,0x14,0x6B,0x87,0xAE});
    chameleon_hitag2_brev48((uint8_t[]){0x92,0x80,0x94,0xA4,0xA5,0xA6}, out);
    expect6("brev48 928094A4A5A6", out, (uint8_t[]){0x65,0xA5,0x25,0x29,0x01,0x49});

    // edge cases (edgeCasesAreSymmetric)
    chameleon_hitag2_brev48((uint8_t[]){0,0,0,0,0,0}, out);
    expect6("brev48 zeros", out, (uint8_t[]){0,0,0,0,0,0});
    chameleon_hitag2_brev48((uint8_t[]){0xFF,0xFF,0xFF,0xFF,0xFF,0xFF}, out);
    expect6("brev48 ones", out, (uint8_t[]){0xFF,0xFF,0xFF,0xFF,0xFF,0xFF});

    // own inverse (isItsOwnInverse)
    uint8_t k[6] = {0xA1,0xB2,0xC3,0xD4,0xE5,0xF6}, tmp[6];
    chameleon_hitag2_brev48(k, tmp);
    chameleon_hitag2_brev48(tmp, out);
    expect6("brev48 own inverse", out, k);

    // key from pages: page4=01234567, page5=89AB.... -> 0123456789AB
    uint8_t pages[32];
    memset(pages, 0, sizeof(pages));
    pages[16]=0x01; pages[17]=0x23; pages[18]=0x45; pages[19]=0x67; // page4
    pages[20]=0x89; pages[21]=0xAB; pages[22]=0xCC; pages[23]=0xDD; // page5
    uint8_t key6[6];
    chameleon_hitag2_key_from_pages(pages, key6);
    expect6("key_from_pages", key6, (uint8_t[]){0x01,0x23,0x45,0x67,0x89,0xAB});

    printf(fails ? "\n%d FAILED\n" : "\nALL PASS\n", fails);
    return fails ? 1 : 0;
}
