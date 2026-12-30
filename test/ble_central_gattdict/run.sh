#!/bin/bash
set -e
cd "$(dirname "$0")"
ENG=../../applications/system/ble_central/engine
gcc -Wall -Wextra -I "$ENG" \
    -o /tmp/bce_gattdict_test bce_gattdict_test.c "$ENG/bce_gattdict.c"
/tmp/bce_gattdict_test
