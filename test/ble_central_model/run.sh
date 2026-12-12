#!/bin/bash
set -e
cd "$(dirname "$0")"
ENG=../../applications/system/ble_central/engine
gcc -Wall -Wextra -I "$ENG" -o /tmp/bce_model_test bce_model_test.c "$ENG/bce_model.c"
/tmp/bce_model_test
