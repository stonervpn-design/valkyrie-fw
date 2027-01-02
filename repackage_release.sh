#!/bin/bash
# Build the flashable release set for both variants:
#   valkyrie-v2.1-<V>.tgz          radio-less self-update (leaves BLE stack as-is)
#   valkyrie-v2.1-<V>.dfu          core1 firmware image only (radio-less by nature)
#   valkyrie-v2.1-<V>-fullble.tgz  self-update that ALSO swaps Light -> FULL BLE stack
# plus valkyrie-fullble-stack.tgz  generic Light->Full swap (= gates fullble base)
set -e
cd /home/mob/vkbuild
PY=toolchain/x86_64-linux/bin/python3.11
OUT=dist/release_v2.1
RADIO=lib/stm32wb_copro/firmware/stm32wb5x_BLE_Stack_full_fw.bin
RADIOADDR=0x080CE000
OBDATA=scripts/ob_custradio.data
rm -rf "$OUT"; mkdir -p "$OUT"

pkg_variant() {
  V="$1"   # auto | gates
  echo "=== build $V ==="
  bash fbt COMPACT=1 DEBUG=0 VALKYRIE_VARIANT="$V" updater_package >/dev/null 2>&1
  DFU=build/f7-firmware-C/firmware.dfu
  STG=build/f7-updater-C/updater.bin
  RES=build/f7-firmware-C/resources

  # 1) radio-less self-update bundle
  RL=dist/f7-C/rel-$V-radioless
  rm -rf "$RL"
  $PY scripts/update.py generate -d "$RL" -v valkyrie-v2.1 -t f7 \
      --stage "$STG" --dfu "$DFU" -r "$RES" >/dev/null 2>&1
  echo "  [$V radioless] $(grep -E '^Radio:' "$RL"/update.fuf)"
  tar -C "$(dirname "$RL")" -czf "$OUT/valkyrie-v2.1-$V.tgz" "$(basename "$RL")"

  # 2) core1 .dfu (radio-less by nature)
  cp "$DFU" "$OUT/valkyrie-v2.1-$V.dfu"

  # 3) FULL BLE stack swap self-update bundle
  FB=dist/f7-C/rel-$V-fullble
  rm -rf "$FB"
  $PY scripts/update.py generate -d "$FB" -v valkyrie-v2.1 -t f7 \
      --stage "$STG" --dfu "$DFU" -r "$RES" \
      --radio "$RADIO" --radioaddr "$RADIOADDR" --radiotype ble_full --obdata "$OBDATA" >/dev/null 2>&1
  echo "  [$V fullble] $(grep -E '^Radio:' "$FB"/update.fuf) $(grep -E '^Radio address:' "$FB"/update.fuf)"
  tar -C "$(dirname "$FB")" -czf "$OUT/valkyrie-v2.1-$V-fullble.tgz" "$(basename "$FB")"
}

pkg_variant auto
pkg_variant gates

# generic Light->Full swap package = gates fullble (best flash margin under Full stack)
cp "$OUT/valkyrie-v2.1-gates-fullble.tgz" "$OUT/valkyrie-fullble-stack.tgz"

echo "=== release assets ==="
ls -l "$OUT"
