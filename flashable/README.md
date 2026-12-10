# Valkyrie — flashable firmware

Pre-built, ready-to-flash Valkyrie F7 firmware. Two single-domain variants
(the `VALKYRIE_VARIANT` build split) so each Flipper carries only the Sub-GHz
decoders it needs:

| Variant  | Contains (Sub-GHz decoders)                                   | firmware size | C2 margin |
|----------|---------------------------------------------------------------|---------------|-----------|
| **gates**| Gates / garage / shutter / blind / sensor protocols only      | 753,705 B     | ~126 KB   |
| **auto** | Automotive (car key / RKE / rolling-code) protocols only      | 813,105 B     | ~67 KB    |

Shared base protocols (RAW, BinRAW, Princeton, KeeLoq) are in both. Apps and
UI are identical in both; only the decoder registry differs.

> A `.sub` captured on one variant will **not** decode on the other — capture
> and analyse on the Flipper that carries the matching variant.

## Files

| File                       | What it is                          | How to flash |
|----------------------------|-------------------------------------|--------------|
| `valkyrie-v2.1-gates.tgz`  | Full self-update bundle (gates)     | qFlipper → **Install from file** → pick the `.tgz`. Or unpack onto the SD `/update` folder and self-update on-device. |
| `valkyrie-v2.1-gates.dfu`  | Firmware-only Core1 image (gates)   | DFU mode (hold **Back + Left** on boot) → web updater / `qFlipper-cli firmware <file>`. No resources. |
| `valkyrie-v2.1-auto.tgz`   | Full self-update bundle (auto)      | Same as the gates `.tgz`. |
| `valkyrie-v2.1-auto.dfu`   | Firmware-only Core1 image (auto)    | Same as the gates `.dfu`. |

The `.tgz` is the one to use for a normal update — it carries firmware +
resources and installs through qFlipper in one step. The `.dfu` is the
firmware-only fallback for a DFU/web flow (does not touch SD resources).

## Build provenance

- Built from the current working tree (automotive + gate TX encoders, plus the
  Fiat V1 "Chameleon Ultra Key" scene — receive a Hitag2 key from the companion
  app over BLE and auto-apply it to the fob with no key entry),
  `VALKYRIE_VARIANT=gates` / `=auto`, `COMPACT=1 DEBUG=0`, in WSL on native ext4.
- This rebuild ships all 144 SubGHz TX encoder plugins (`enc_*.fal`) into
  `apps_data/subghz/plugins/`. A prior incomplete build left ~25 car/gate
  encoders out, so transmitting those protocols failed with
  "Error in protocol parameters description"; both `.tgz` bundles now carry
  every encoder.
- Version tag: `v2.1`.
- Both images sit below the radio/SFSA boundary `0x080D7000`, so they flash and
  commit cleanly.

_These files are regenerated on each firmware update._
