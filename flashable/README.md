# Valkyrie — flashable firmware

Pre-built, ready-to-flash Valkyrie F7 firmware. Two single-domain variants
(the `VALKYRIE_VARIANT` build split) so each Flipper carries only the Sub-GHz
decoders it needs:

| Variant  | Contains (Sub-GHz decoders)                                   | firmware size | C2 margin |
|----------|---------------------------------------------------------------|---------------|-----------|
| **gates**| Gates / garage / shutter / blind / sensor protocols only      | 753,412 B     | ~124 KB   |
| **auto** | Automotive (car key / RKE / rolling-code) protocols only      | 812,812 B     | ~66 KB    |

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

> **Install the `.tgz`, not the `.dfu`, for a normal update.** The `.tgz`
> carries the firmware **and the SD resources** — including every Sub-GHz
> plugin (`apps_data/subghz/plugins/*.fal`) and the external apps. The `.dfu`
> is the Core1 firmware image **only**: it does **not** write any plugins to
> the SD card. If you flash the `.dfu` by itself, protocols whose encoder/
> decoder plugin is missing fail at runtime with errors like **"PSA encoder
> plugin missing / old — update SD resources"** or *"Error in protocol
> parameters description"*. Flashing the matching `.tgz` (which includes
> `enc_psa.fal` and the full plugin set) fixes that. Use the `.dfu` only for a
> pure DFU/web recovery flow, and follow it with the `.tgz` to restore
> resources.

The `.tgz` installs through qFlipper → **Install from file** in one step.
Set **Settings → System → Sleep Method → Legacy** before a full firmware
install, or the Flipper can crash mid-flash.

## Build provenance

- Built from the current working tree, `VALKYRIE_VARIANT=gates` / `=auto`,
  `COMPACT=1 DEBUG=0`, in WSL on native ext4.
- **External CC1101 auto-detect (all RF apps):** every Sub-GHz app now uses the
  external CC1101 module when one is connected and falls back to the Flipper's
  internal radio when it is not. Converted apps include Clemsa MV12, Gate
  de Bruijn, Car Breaker 19, MDC1200, Nissan Dashboard, Valkyrie TPMS, Sub-GHz
  Spectrum, Sub-GHz Modulation Analyzer, the Pandora apps (ESP32 / ARM / PIC),
  and the Predator Security Suite. (These are external `.fap` apps, so they
  ship inside the `.tgz` resources, not the `.dfu`.)
- Both `.tgz` bundles ship the full Sub-GHz plugin set in
  `apps_data/subghz/plugins/` (incl. `enc_psa.fal`), packed into
  `resources.ths`. Install the `.tgz` — the `.dfu` carries no plugins.
- Version tag: `v2.1`.
- Both images sit below the radio/SFSA boundary `0x080D7000`, so they flash and
  commit cleanly.

_These files are regenerated on each firmware update._
