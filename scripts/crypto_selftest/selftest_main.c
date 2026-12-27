/* Host runner for the firmware crypto self-tests - no Flipper required.
 * Compiles the real engine sources (see run.sh) and runs each test's
 * known-answer oracle. Exit code 0 only if every test passes. */
#include <stdio.h>
#include "hitag2_core.h"
#include "hitag2_hell.h"
#include "psa_crypto_bf.h"

int main(void) {
    struct {
        const char* name;
        bool (*fn)(void);
    } tests[] = {
        {"hitag2_fiat_self_test (cipher: fast vs reference + invert round-trip)", hitag2_fiat_self_test},
        {"hitag2_hell_self_test (state recovery over 8 known keys)", hitag2_hell_self_test},
        {"psa_crypto_self_test  (TEA round-trip + end-to-end BF1/BF2 recovery)", psa_crypto_self_test},
    };
    int all_ok = 1;
    for(size_t i = 0; i < sizeof(tests) / sizeof(tests[0]); i++) {
        int ok = tests[i].fn() ? 1 : 0;
        printf("[%s] %s\n", ok ? "PASS" : "FAIL", tests[i].name);
        all_ok &= ok;
    }
    printf("\n%s\n", all_ok ? "ALL PASS" : "FAILURE");
    return all_ok ? 0 : 1;
}
