#!/bin/bash
set -e
cd "$(dirname "$0")"
ENG=../../applications/system/ble_central/engine
BLE_GLUE=../../targets/f7/ble_glue
FURI_BLE=../../targets/f7/ble_glue/furi_ble
gcc -Wall -Wextra -I "$ENG" -I "$BLE_GLUE" -I "$FURI_BLE" \
    -o /tmp/bce_adv_test bce_adv_test.c "$ENG/bce_adv.c"
/tmp/bce_adv_test
