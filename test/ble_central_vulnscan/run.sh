#!/bin/bash
set -e
cd "$(dirname "$0")"
ENG=../../applications/system/ble_central/engine
gcc -Wall -Wextra -I "$ENG" \
    -o /tmp/bce_vulnscan_test bce_vulnscan_test.c "$ENG/bce_vulnscan.c" "$ENG/bce_model.c"
/tmp/bce_vulnscan_test
