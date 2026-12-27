#!/usr/bin/env bash
# Run the firmware's crypto self-tests on the host - no Flipper needed, ~instant.
# The Hitag2 and PSA crackers are deterministic, so a failure here is a real
# regression: catch it before flashing, not after a fob won't clone. Needs gcc.
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
HELL="$ROOT/applications/valkyrie/valkyrie_hitag2_hell/helpers"
PP="$ROOT/applications/valkyrie/ProtoPirate/protocols"

gcc -O2 -std=gnu11 -Wall \
    -I"$HERE/stubs" -I"$HELL" -I"$PP" \
    "$HERE/selftest_main.c" \
    "$HELL/hitag2_core.c" "$HELL/hitag2_hell.c" \
    "$PP/psa_crypto.c" "$PP/psa_crypto_bf.c" \
    -o "$HERE/crypto_selftest"

"$HERE/crypto_selftest"
