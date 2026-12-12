#!/bin/bash
set -e
cd "$(dirname "$0")"
ENG=../../applications/system/ble_central/engine
gcc -Wall -Wextra -I "$ENG" \
    -o /tmp/bce_capture_test bce_capture_test.c "$ENG/bce_capture.c" "$ENG/bce_model.c"
/tmp/bce_capture_test
