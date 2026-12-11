#!/usr/bin/env bash
# Host-compile the pure keyconvert port and run its vectors.
set -e
D="$(cd "$(dirname "$0")" && pwd)"
SRC="$D/../../applications/main/nfc/helpers/chameleon_ble/chameleon_keyconvert.c"
gcc -Wall -Wextra -o "$D/test_keyconvert" "$D/test_keyconvert.c" "$SRC"
"$D/test_keyconvert"
