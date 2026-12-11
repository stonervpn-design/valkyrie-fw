#!/bin/sh
# Host test for the Chameleon frame codec. Pure C, no Furi deps.
set -e
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
hdir="$here/../../applications/main/nfc/helpers/chameleon_ble"
cc=${CC:-gcc}
out=$(mktemp)
"$cc" -std=c11 -Wall -Wextra -I"$hdir" -o "$out" \
    "$here/test_chameleon_frame.c" \
    "$hdir/chameleon_frame.c"
"$out"
