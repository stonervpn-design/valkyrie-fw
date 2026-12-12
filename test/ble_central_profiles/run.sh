#!/bin/bash
set -e
cd "$(dirname "$0")"
ENG=../../applications/system/ble_central/engine
PROF=../../applications/system/ble_central/profiles
BLE_GLUE=../../targets/f7/ble_glue
gcc -Wall -Wextra -I "$ENG" -I "$PROF" -I "$BLE_GLUE" \
    -o /tmp/bce_profiles_test bce_profiles_test.c "$PROF/bce_profiles.c" "$ENG/bce_adv.c"
/tmp/bce_profiles_test
