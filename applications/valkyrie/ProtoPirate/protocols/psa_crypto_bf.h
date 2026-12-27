#pragma once

#include "bruteforce_types.h"

void psa_brute_force_run(BruteForceState* state);
int32_t psa_brute_force_thread_entry(void* arg);

// Deterministic, host-runnable verification of the PSA cipher + brute force:
// TEA round-trip, schedule-vs-reference encrypt, and end-to-end recovery of a
// planted key. Returns true if every check passes. See scripts/crypto_selftest/.
bool psa_crypto_self_test(void);
