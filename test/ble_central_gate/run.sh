#!/bin/bash
set -e
cd "$(dirname "$0")"
APP=../../applications/system/ble_central
gcc -Wall -Wextra -I "$APP" -o /tmp/bce_gate_test bce_gate_test.c
/tmp/bce_gate_test
