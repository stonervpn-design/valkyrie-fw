# Valkyrie — flashable firmware

Pre-built, ready-to-flash Valkyrie F7 firmware.

---

## ⚠️ Requires the Full BLE radio stack

Valkyrie's Bluetooth features — **Connect to Chameleon Ultra over BLE**, the new **BLE Central**
app (Apps → Bluetooth: scan, connect, explore/read/write/subscribe GATT, capture to SD, and a
Vuln Hunt that audits a selected peer — passive by default, active probe opt-in), and any
other BLE-central function — require the **Full** STM32WB BLE radio stack. **Stock Flippers ship with the _Light_
stack**, which cannot act as a BLE central. The firmware still **boots and runs** on a Light-stack
Flipper; the BLE-central features are simply unavailable until you switch to the Full stack.

> **If you flash Valkyrie onto another Flipper, check its radio stack first.** It is easy to forget
> a second device is still on the stock Light stack.

**Check which stack you are on** — Settings → About, or over the CLI `device_info`:

| | Light (stock) | Full (needed for BLE) |
|-------------------|---------------|-----------------------|
| `radio_stack_type` | `3` | `1` |
| `radio_stack_flash` | ~117 K | ~152 K |

### Flashing the Full BLE stack (Light → Full) — do this deliberately

This is a **one-time radio swap**, separate from a normal firmware update. The radio core (FUS)
rewrites the coprocessor, which is the one operation that can brick the radio if interrupted — so
follow these steps exactly:

1. **Settings → System → Sleep Method → Legacy** first. (Required, or the Flipper can crash during
   the update's reboot cycle.)
2. Charge the battery and use a **known-good data USB-C cable**.
3. Install **`valkyrie-fullble-stack.tgz`** via qFlipper → *Install from file* (or unpack it onto the
   SD `/update` folder and self-update on-device). It installs the Full radio stack **and** a base
   firmware in one pass.
4. **Expect the screen to go dark and the Flipper to reboot several times** while FUS installs the
   stack. **This is normal and can take a few minutes — do NOT unplug it or press any buttons during
   this phase.** Interrupting the radio write is the one thing that can brick the radio.
5. When it boots back to the desktop, confirm with `device_info` → `radio_stack_type: 1`.
6. Flash your preferred variant below (**`-auto`** or **`-gates`**) — those packages are radio-less
   and will **not** disturb the Full stack.

### If it looks stuck or will not power on afterward

The radio swap genuinely blanks the screen with no USB for a while — wait it out first. If it stays
dark and unresponsive:

1. **Unplug the USB cable.** DFU/recovery **will not engage while USB power is connected.**
2. Hold **BACK** alone for **~30 seconds** to force a reboot.
3. Still dark? Unplugged, hold **LEFT + BACK**, then release **BACK** and keep holding **LEFT** until
   the **blue LED** lights → that is DFU. Plug in and use **qFlipper → Repair** (reinstalls firmware
   *and* a radio stack cleanly).

---

## Variants

Two single-domain variants (the `VALKYRIE_VARIANT` build split) so each Flipper carries only the
Sub-GHz decoders it needs:

| Variant   | Contains (Sub-GHz decoders)                              | firmware size | margin under Full stack |
|-----------|----------------------------------------------------------|---------------|-------------------------|
| **gates** | Gates / garage / shutter / blind / sensor protocols only | 761,524 B     | ~80 KB                  |
| **auto**  | Automotive (car key / RKE / rolling-code) protocols only | 820,900 B     | ~22 KB                  |

Shared base protocols (RAW, BinRAW, Princeton, KeeLoq) are in both. Apps and UI are identical; only
the decoder registry differs.

> A `.sub` captured on one variant will **not** decode on the other — capture and analyse on the
> Flipper that carries the matching variant.

## Files

| File                           | What it is                                        | Radio stack | How to flash |
|--------------------------------|---------------------------------------------------|-------------|--------------|
| `valkyrie-v2.1-auto.tgz`       | Full self-update bundle (auto)                    | **leaves it unchanged** | qFlipper → *Install from file*. Or unpack onto SD `/update` and self-update. |
| `valkyrie-v2.1-auto.dfu`       | Core1 firmware image only (auto)                  | **leaves it unchanged** | DFU (hold **Back + Left** on boot) → web updater / `qFlipper-cli`. No resources. |
| `valkyrie-v2.1-gates.tgz`      | Full self-update bundle (gates)                   | **leaves it unchanged** | Same as the auto `.tgz`. |
| `valkyrie-v2.1-gates.dfu`      | Core1 firmware image only (gates)                 | **leaves it unchanged** | Same as the auto `.dfu`. |
| `valkyrie-v2.1-auto-fullble.tgz`  | auto variant **+** one-time Light → Full BLE stack swap  | **installs Full stack** | One-pass: Full radio stack **and** the auto variant together. Follow the *Flashing the Full BLE stack* steps. No second variant flash needed. |
| `valkyrie-v2.1-gates-fullble.tgz` | gates variant **+** one-time Light → Full BLE stack swap | **installs Full stack** | One-pass: Full radio stack **and** the gates variant together. Follow the *Flashing the Full BLE stack* steps. No second variant flash needed. |
| `valkyrie-fullble-stack.tgz`   | One-time Light → Full BLE stack swap (+ base fw = gates) | **installs Full stack** | See *Flashing the Full BLE stack* above. Generic swap (gates base — best flash margin); then flash your variant if different. The per-variant `-fullble` packages above are simpler if you already know your variant. |

> **The `-auto` / `-gates` `.tgz` and `.dfu` are radio-less** — they update firmware and resources
> only and never touch your radio stack, so they are safe on either stack and will not revert a Full
> stack back to Light. Only `valkyrie-fullble-stack.tgz` changes the radio.

> **Install the `.tgz`, not the `.dfu`, for a normal update.** The `.tgz` carries the firmware **and
> the SD resources** — including every Sub-GHz plugin (`apps_data/subghz/plugins/*.fal`) and the
> external apps. The `.dfu` is the Core1 firmware image **only**: it writes no plugins to the SD
> card, so protocols whose plugin is missing fail at runtime (e.g. *"PSA encoder plugin missing —
> update SD resources"*). Use the `.dfu` only for a pure DFU/web recovery flow, and follow it with
> the matching `.tgz` to restore resources.

Set **Settings → System → Sleep Method → Legacy** before any full firmware install, or the Flipper
can crash mid-flash.

## Build provenance

- Built from the current working tree, `VALKYRIE_VARIANT=gates` / `=auto`, `COMPACT=1 DEBUG=0`, in
  WSL on native ext4.
- **BLE central support:** the firmware integrates the STM32WB BLE central role (GATT client) used by
  *Connect to Chameleon Ultra over BLE*. This requires the Full radio stack at runtime; on a Light
  stack the feature reports "unsupported" and the rest of the firmware is unaffected.
- **External CC1101 auto-detect (all RF apps):** every Sub-GHz app uses an external CC1101 module when
  one is connected and falls back to the Flipper's internal radio otherwise. These are external
  `.fap` apps, so they ship inside the `.tgz` resources, not the `.dfu`.
- Both `.tgz` bundles ship the full Sub-GHz plugin set in `apps_data/subghz/plugins/` (incl.
  `enc_psa.fal`), packed into `resources.ths`. Install the `.tgz` — the `.dfu` carries no plugins.
- Version tag: `v2.1`. Both images sit below the **Full**-stack secure boundary `0x080CE000`
  (843,776 B), so they flash and commit cleanly on the Full stack.

_These files are regenerated on each firmware update._
