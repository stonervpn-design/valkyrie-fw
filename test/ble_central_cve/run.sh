#!/bin/bash
set -e
cd "$(dirname "$0")"
ENG=../../applications/system/ble_central/engine
gcc -Wall -Wextra -I "$ENG" \
    -o /tmp/bce_cve_test bce_cve_test.c "$ENG/bce_cve.c"
/tmp/bce_cve_test
