#!/usr/bin/env bash
# Build + run the KeeLoq next-code round-trip proof (Task 1).
# GUARD: fail if the firmware cipher in keeloq_common.c has drifted from the
# taps transcribed into test_keeloq_next_code.c (per keeloq-cipher skill).
set -euo pipefail
cd "$(dirname "$0")"
SRC=../../lib/subghz/protocols/keeloq_common.c

guard() {
    local pat="$1"
    if ! grep -qF "$pat" "$SRC"; then
        echo "GUARD FAIL: keeloq_common.c no longer contains: $pat"
        echo "  -> firmware cipher drifted; update test_keeloq_next_code.c to match and re-verify."
        exit 2
    fi
}
guard 'bit(KEELOQ_NLF, g5(x, 1, 9, 20, 26, 31))'
guard 'bit(KEELOQ_NLF, g5(x, 0, 8, 19, 25, 30))'
guard 'bit(key, r & 63)'
guard 'bit(key, (15 - r) & 63)'
guard 'r < 528'
# Guard the override mask expression against generic.c.
GEN=../../lib/subghz/blocks/generic.c
if ! grep -qF '0xFFFFFFFFUL >> (32 - cnt_len)' "$GEN"; then
    echo "GUARD FAIL: generic.c override mask expression changed; update test_keeloq_next_code.c."
    exit 2
fi
echo "GUARD OK: keeloq_common.c cipher taps + generic.c override mask match the test."

gcc -O2 -Wall -Wextra -Werror -o /tmp/test_keeloq_next_code test_keeloq_next_code.c
/tmp/test_keeloq_next_code
