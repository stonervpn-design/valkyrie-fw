/*
 * Host round-trip proof for the rolling-code "Next Code" feature (Task 1).
 *
 * Proves the irreducible cryptographic claim of the feature: stepping the
 * KeeLoq counter by +N yields a valid, distinct, forward hop that decrypts
 * back to counter+N (with field wrap), for N = 1,2,3.
 *
 * The encrypt/decrypt below are a VERBATIM transcription of the shipping
 * primitive in lib/subghz/protocols/keeloq_common.c:12-27, which matches the
 * keeloq-cipher skill's constants table (NLF 0x3A5C742E; NLF taps {1,9,20,26,31}
 * on encrypt / {0,8,19,25,30} on decrypt; linear taps {0,16}/{31,15}; key index
 * r&63; 528 rounds). run.sh GUARDS this: if keeloq_common.c no longer contains
 * these exact taps, the build fails, so this test cannot silently drift from
 * the firmware cipher.
 *
 * Standard KeeLoq hopping plaintext layout (see keeloq.c:338-341):
 *     P = (btn<<28) | ((serial & 0x3FF)<<16) | (cnt & 0xFFFF)
 * so the 16-bit counter is the low half of the decrypted hop.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

/* Shared, pure next-code stepping logic — the exact function the scene uses. */
#include "../../applications/main/subghz/helpers/subghz_next_code.h"

#define KEELOQ_NLF 0x3A5C742E
#define bit(x, n) (((x) >> (n)) & 1)
#define g5(x, a, b, c, d, e) \
    (bit(x, a) + bit(x, b) * 2 + bit(x, c) * 4 + bit(x, d) * 8 + bit(x, e) * 16)

static uint32_t kl_encrypt(const uint32_t data, const uint64_t key) {
    uint32_t x = data, r;
    for(r = 0; r < 528; r++)
        x = (x >> 1) ^ ((bit(x, 0) ^ bit(x, 16) ^ (uint32_t)bit(key, r & 63) ^
                         bit(KEELOQ_NLF, g5(x, 1, 9, 20, 26, 31)))
                        << 31);
    return x;
}

static uint32_t kl_decrypt(const uint32_t data, const uint64_t key) {
    uint32_t x = data, r;
    for(r = 0; r < 528; r++)
        x = (x << 1) ^ bit(x, 31) ^ bit(x, 15) ^ (uint32_t)bit(key, (15 - r) & 63) ^
            bit(KEELOQ_NLF, g5(x, 0, 8, 19, 25, 30));
    return x;
}

static uint32_t hop_plaintext(uint8_t btn, uint32_t serial, uint16_t cnt) {
    return ((uint32_t)btn << 28) | ((serial & 0x3FF) << 16) | (uint32_t)cnt;
}

static int fails = 0;
#define CHECK(cond, msg, ...)                               \
    do {                                                    \
        if(!(cond)) {                                       \
            printf("FAIL: " msg "\n", ##__VA_ARGS__);       \
            fails++;                                         \
        }                                                   \
    } while(0)

int main(void) {
    /* Step 1 (skill pt2): bit-exact encrypt/decrypt round-trip, random P,k. */
    srand(1);
    for(int i = 0; i < 2000; i++) {
        uint32_t p = ((uint32_t)rand() << 16) ^ (uint32_t)rand();
        uint64_t k = ((uint64_t)rand() << 40) ^ ((uint64_t)rand() << 16) ^ (uint64_t)rand();
        CHECK(kl_decrypt(kl_encrypt(p, k), k) == p, "round-trip P=%08X", p);
    }

    /* Feature fixture: arbitrary device key, serial, button, captured counter. */
    const uint64_t K = 0x0123456789ABCDEFULL;
    const uint32_t S = 0x0C1A9; /* serial; only low 10 bits enter the hop */
    const uint8_t B = 0x2;
    const uint16_t C = 0x1A2B; /* captured counter */

    /* Step for N=1,2,3: the generated next hop decrypts back to C+N, distinct. */
    uint32_t hops[4];
    for(int n = 0; n <= 3; n++) {
        uint16_t cnt = (uint16_t)(C + n);
        uint32_t hop = kl_encrypt(hop_plaintext(B, S, cnt), K);
        hops[n] = hop;
        uint32_t back = kl_decrypt(hop, K);
        uint16_t rec = (uint16_t)(back & 0xFFFF);
        CHECK(rec == cnt, "next-code N=%d: recovered cnt %04X != %04X", n, rec, cnt);
        CHECK(
            (uint8_t)((back >> 28) & 0xF) == B,
            "next-code N=%d: button not preserved (%X)",
            n,
            (unsigned)((back >> 28) & 0xF));
    }
    for(int a = 0; a <= 3; a++)
        for(int b = a + 1; b <= 3; b++)
            CHECK(hops[a] != hops[b], "hops N=%d and N=%d are identical (%08X)", a, b, hops[a]);

    /* 16-bit counter wrap: anchor 0xFFFF, +1 -> 0x0000. */
    {
        uint16_t cnt = (uint16_t)(0xFFFF + 1); /* == 0x0000 */
        uint32_t hop = kl_encrypt(hop_plaintext(B, S, cnt), K);
        uint16_t rec = (uint16_t)(kl_decrypt(hop, K) & 0xFFFF);
        CHECK(rec == 0x0000, "wrap: 0xFFFF+1 recovered %04X != 0000", rec);
    }

    /*
     * Shared next-code stepping proof — the exact subghz_next_code_step() the
     * scene calls. KeeLoq 16-bit modular wrap; Security+ v2 28-bit window
     * [0x0E500000,0x0FFFFFFE] wrapping to the 0x0E500000 floor; zero-length
     * guard (collapses to 0 -> gating must exclude it).
     */
    {
        /* KeeLoq 16-bit: +N within the field; 0xFFFF+1 wraps to 0. */
        CHECK(subghz_next_code_step(0x1A2Bu, 1, 16) == 0x1A2Cu, "step16 +1");
        CHECK(subghz_next_code_step(0x1A2Bu, 3, 16) == 0x1A2Eu, "step16 +3");
        CHECK(subghz_next_code_step(0xFFFFu, 1, 16) == 0x0000u, "step16 wrap");

        /* Security+ v2: +N inside the window; stepping off the top wraps to
         * the 0x0E500000 floor, NOT to 0. */
        CHECK(subghz_next_code_step(0x0E500000u, 1, 28) == 0x0E500001u, "step28 floor+1");
        CHECK(subghz_next_code_step(0x0EABCDEFu, 3, 28) == 0x0EABCDF2u, "step28 mid+3");
        CHECK(subghz_next_code_step(0x0FFFFFFEu, 1, 28) == 0x0E500000u, "step28 top wraps to floor");
        CHECK(subghz_next_code_step(0x0FFFFFFEu, 2, 28) == 0x0E500001u, "step28 top+2 into window");
        /* Anchor below the floor snaps into the window. */
        CHECK(subghz_next_code_step(0x00000005u, 1, 28) == 0x0E500001u, "step28 below-floor snap");

        /* Zero-length -> 0 (no counter): gating must treat as unavailable. */
        CHECK(subghz_next_code_step(0x1A2Bu, 1, 0) == 0u, "step0 collapses");
    }

    if(fails == 0) {
        printf(
            "PASS: next-code round-trip (keeloq round-trip, N+1..N+3, button, wrap) "
            "+ shared step (keeloq 16-bit wrap, secplus 28-bit window wrap, zero-length)\n");
        return 0;
    }
    printf("FAILED: %d check(s)\n", fails);
    return 1;
}
