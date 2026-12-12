# Connect to Chameleon Ultra over BLE — Design

**Status:** Draft for approval (brainstorming hard gate). No implementation until approved.
**Date:** 2026-12-11
**Target:** valkyrie-fw (branch `feat/external-cc1101-all-rf-apps`), F7 / STM32WB55.

## Intent and why

Add a **"Connect to Chameleon Ultra"** option inside the Flipper's **NFC app** that talks to a
Chameleon Ultra directly over **Bluetooth LE**, with **no ESP32 or other bridge**. The Flipper acts
as the BLE **central**; the Chameleon is the peripheral exposing a Nordic UART Service (NUS). This
lets the user drive their Chameleon Ultra from the Flipper as a single tool instead of carrying a
phone or an ESP32 relay.

This is the productized version of a spike that is already **proven on hardware** (2026-12-11): the
Flipper scanned, found `ChameleonUltra`, connected, discovered NUS, and read the Chameleon app
version (v2.3) over our own implementation of the Chameleon command protocol. The hard prerequisite —
the **Full BLE radio stack** — is already installed on the device and verified (`radio_stack_type=1`,
`radio_alive=true`). This feature is now pure firmware work and requires **no further radio/FUS
operation**.

## Goals

- A new entry **"Connect to Chameleon Ultra"** on the NFC app main menu (`nfc_scene_start.c`).
- **Capability 1 — Connect + slots + status:** scan for and connect to a Chameleon over BLE; show
  app/git version, model, battery, active slot, and the enabled slots with their tag types/nicknames.
- **Capability 2 — Arm emulation:** choose a slot, set it active, put the Chameleon into tag/emulation
  mode, and persist. ("Send N+1"-style one-button arm.)
- **Capability 3 — Read a tag → slot:** have the Chameleon read a physical tag (HF and LF) and store
  the result into a chosen Chameleon slot so it can then be emulated.
- **Capability 4 — Write to a tag:** have the Chameleon write/clone data onto a physical blank/magic
  tag (HF and LF).
- **Capability 5 — Hitag2 → fob (direct, no phone):** read/crack a 125 kHz Hitag2 automotive
  transponder on the Chameleon over BLE, obtain the key/pages, convert to the fob key form on the
  Flipper, and hand it to the **existing** Fiat-V1 fob-apply path — replacing the phone/APK bridge
  that currently pushes `SET_FOB 0x30`. This is the key reason the direct BLE link matters for the
  automotive workflow.
- Ships in **both** carrier variants: `auto` and `gates`.
- Robust connect UX: scan list, connect/disconnect, clear status and error reporting, clean teardown
  (restore advertising on exit).

## Non-goals (v1)

- No ESP32 / USB-host path (explicitly rejected by the user).
- No changes to the Chameleon's own firmware (it already speaks the protocol we implement against).
- No Chameleon DFU/firmware-update-over-BLE from the Flipper.
- No cryptographic attacks computed *on the Flipper itself*. The Flipper orchestrates the Chameleon's
  own commands and may port small key *conversion* logic (Capability 5's Hitag2 `KeyConvert`), but
  does not run attack math. v1 orchestrates the Chameleon's **Hitag2** read/crack (Capability 5);
  orchestrating MIFARE key recovery (nested/darkside/hardnested) is fast-follow.
- No re-doing the radio stack swap. The Full stack is in place; we never touch FUS again.

## Anti-goals (these make it a failure even if it "works")

- **Bricking or destabilizing the radio again.** The feature must flash via a **radio-less** update
  package only. Any task that bundles a radio image or touches option bytes is out of bounds.
- **Silent wrong writes.** Capability 4 writing to a tag must confirm the Chameleon's success status
  before claiming success; a failed/declined write must surface the Chameleon's error, never a false
  "done".
- **A connect flow that hangs with no feedback.** Every BLE operation has a timeout and a visible
  error; the UI never sits on a blank "connecting…" forever (this is the failure mode we lived
  through on the radio side and must not reproduce in the app).
- **Blowing the `auto` flash budget.** `auto` sits close to the Full-stack secure-flash boundary;
  shipping an `auto` build that overruns it is a failure.

## Constraints

- **Flash budget.** Firmware must end below the Full-stack SFSA at **0x080CE000** (free-end
  843776 B). Measured headroom: `gates` ~82 KB (comfortable for the full feature); `auto` ~marginal
  even before this feature. With the **full/wide** tag set + Classic key-mgmt UI, `auto` is expected
  to overrun. **Task 1 is a fit check**; the plan treats the `auto` trim (Approach 4) as the likely
  outcome: `gates` carries everything, `auto` carries the prioritized subset that fits. The BLE
  central code (`central.c`) costs ~12.6 KB.
- **Central dependency.** Relies on `targets/f7/ble_glue/furi_ble/central.{c,h}` (from upstream
  PR #4436) plus the small `furi_hal_bt_is_central_supported()` / GAP central-role patches already in
  the tree from the spike. These are the foundation; the feature adds a Chameleon client on top.
- **Full stack required at runtime.** The scene must check `furi_hal_bt_is_central_supported()` and,
  if false (a Light-stack device), show "Requires Full BLE stack" and exit — never attempt central.
- **Pairing assumed OFF (v1).** The user's Chameleon connected with no pairing. v1 targets
  unauthenticated NUS. If the Chameleon has BLE pairing enabled, v1 shows a clear "enable pairing not
  supported yet" message. Connect-key/bond support is fast-follow.
- **BLE coexistence.** The Flipper BLE stack is normally advertising (peripheral) for the mobile app.
  The scene must `furi_hal_bt_stop_advertising()` before scanning and restore it on exit (proven in
  the spike).
- **Must not regress existing NFC app.** The entry is additive; the rest of the NFC app is untouched.

## Approaches considered

1. **BLE central, reusing PR #4436's `furi_ble/central` + a Chameleon NUS client (CHOSEN).** The
   spike proved this end-to-end. Lowest risk now that the stack and central layer are validated on
   hardware. Cost: carries the ~12.6 KB central code and the AI-written-but-now-hardware-tested
   PR #4436 driver.
2. **BLE central, writing our own GATT client from scratch.** Rejected: PR #4436's client already
   works on this exact hardware; rewriting buys nothing and re-introduces risk.
3. **ESP32 / USB-host bridge.** Rejected by the user's core requirement ("without needing an ESP32").
4. **`auto`-variant scope trim (expected).** The full/wide feature is not expected to fit `auto`.
   Priority order for what `auto` keeps, highest first: (1) connect + status + slots, (2) arm
   emulation, (3) LF EM410x read/write, (4) HF UID-level read/write + Ultralight/NTAG, (5) the long
   LF tail (HID/IOProx/Indala/Viking/Pyramid/Jablotron/FDX-B), (6) full MIFARE Classic clone +
   key-mgmt UI. `auto` keeps the top of this list down to whatever the SFSA allows; `gates` keeps all
   of it. The cut line is set by the Task 1 fit check, not guessed now. `auto` parity for the cut
   items is fast-follow.

## Architecture (the decided how)

Three layers, bottom-up:

**(a) Transport — reuse the spike's proven path.**
`furi_ble/central`: scan → connect → exchange MTU → discover NUS → subscribe to TX notify → write to
RX. NUS UUIDs (little-endian, confirmed correct against the device):
- Service `6E400001-B5A3-F393-E0A9-E50E24DCCA9E`
- RX (write) `6E400002-…`, TX (notify) `6E400003-…`

**(b) Chameleon client — new `chameleon_ble` helper (lib or app-local).**
- **Frame codec (proven in spike):** `SOF=0x11`, `lrc1=LRC(frame[0:1])`, `cmd(BE,2)`, `status(BE,2)`,
  `len(BE,2)`, `head_lrc=LRC(frame[0:8])`, `data[len]`, `data_lrc=LRC(frame[0:9+len])`, where
  `LRC(b)= (0x100 - (sum(b) & 0xFF)) & 0xFF`. Success status = `0x0068`.
- **Async request/response:** write a command frame to RX, collect TX notifications until a full
  frame for the expected `cmd` arrives (handle fragmentation across notifications), with a timeout and
  surfaced error. One in-flight command at a time (the device is request/response).
- **Command IDs** (from the Chameleon fork's `data_cmd.h`):
  - Status: `GET_APP_VERSION 1000`, `GET_GIT_VERSION 1017`, `GET_DEVICE_MODEL 1033`,
    `GET_BATTERY_INFO 1025`, `GET_ACTIVE_SLOT 1018`, `GET_SLOT_INFO 1019`,
    `GET_ENABLED_SLOTS 1023`, `GET_ALL_SLOT_NICKS 1038`, `GET_DEVICE_MODE 1002`,
    `GET_BLE_PAIRING_ENABLE 1036` (to detect the pairing-on case).
  - Arm: `SET_ACTIVE_SLOT 1003`, `SET_SLOT_TAG_TYPE 1004`, `SET_SLOT_ENABLE 1006`,
    `CHANGE_DEVICE_MODE 1001` (reader↔tag), `SLOT_DATA_CONFIG_SAVE 1009`.
  - Read HF: `HF14A_SCAN 2000`. Push into slot: `HF14A_SET_ANTI_COLL_DATA 4001` (UID/ATQA/SAK),
    `MF1_WRITE_EMU_BLOCK_DATA 4000` (Classic dump), `MF0_NTAG_WRITE_EMU_PAGE_DATA 4022` (UL/NTAG).
  - Read LF: `EM410X_SCAN 3000`. Push into slot: `EM410X_SET_EMU_ID 5000`.
  - Hitag2 (Capability 5): `LF_HITAG2_READ 3034`, `LF_HITAG2_CRYPTO_READ 3045`, `LF_HITAG2_CRACK 3047`.
  - Write tag HF: `MF1_AUTH_ONE_KEY_BLOCK 2007` + `MF1_WRITE_ONE_BLOCK 2009`.
  - Write tag LF: `EM410X_WRITE_TO_T55XX 3001`, `LF_T55XX_WRITE 3016`.
- Each command's request args and response layout are documented in the Chameleon fork's
  `data_cmd.h`/handlers; the builder reads those for byte layouts (the plan pins the specific ones per
  task with a test against a captured frame).

**(c) UI — new NFC-app scenes.**
- `nfc_scene_start.c`: add `SubmenuIndexChameleon` → "Connect to Chameleon Ultra".
- New scenes (names illustrative; builder finalizes): `nfc_scene_chameleon_scan` (scan list / connect),
  `nfc_scene_chameleon_menu` (connected hub: Status / Slots / Arm / Read→Slot / Write Tag /
  Hitag2→Fob / Disconnect), `nfc_scene_chameleon_status`, `nfc_scene_chameleon_slots`,
  `nfc_scene_chameleon_read`, `nfc_scene_chameleon_write`, `nfc_scene_chameleon_hitag2`. Registered in
  `nfc_scene_config.h`. The Hitag2→Fob flow then reuses the existing `subghz_scene_fiat_v1_from_cu`
  apply path.
- Connect UX: scan ~5–8 s, list devices advertising NUS or named `ChameleonUltra` (match the spike's
  filter), user selects, connect, land on the hub. On exit: disconnect, `ble_central_deinit`, restore
  advertising.

## Tag-type scope for v1 (DECIDED)

Kept deliberately focused and reliable; breadth beyond this is fast-follow.
- **Read→slot:** HF ISO14443-3A UID + MIFARE Classic 1K/4K (UID/anti-coll level) + MIFARE
  Ultralight/NTAG; LF **EM410x** and **Hitag2** (see Capability 5).
- **Write tag:** MIFARE Classic block write (with a key the user supplies/selects) + EM410x→T5577.
- **Deferred to fast-follow:** full MIFARE Classic *clone* via on-Chameleon key recovery
  (dictionary/nested/darkside) + sector dump + key-management UI; the long LF tail
  (HID/IOProx/Indala/Viking/Pyramid/Jablotron/FDX-B); Ultralight-C; HF14B/ST25TB.

**Hitag2 is explicitly in v1** because it drives the automotive fob workflow (Capability 5).

## Capability 5 — Hitag2 → fob apply path (detail)

Reuses existing, proven firmware; the only new part is sourcing the key from the Chameleon over BLE
instead of from the phone/APK.
- **Read/crack on the Chameleon over BLE:** `LF_HITAG2_READ 3034` (password mode, 8 pages),
  `LF_HITAG2_CRYPTO_READ 3045` (known-key), `LF_HITAG2_CRACK 3047` (key-agnostic malleability
  recovery, 8 pages). Surface the pages/key to the Flipper.
- **Key conversion:** the APK's `KeyConvert` (48-bit Hitag2 key → the 6-byte fob key form) must be
  **ported to firmware** (it currently lives only in `valkyrie-apk`). This is the main new code for
  this capability.
- **Apply (reuse):** feed `{uid, button, key[6]}` into the existing path used by
  `applications/main/subghz/scenes/subghz_scene_fiat_v1_from_cu.c` — cache in `hitag2_key_db`, then
  patch the loaded capture (same UID) or synthesize a fresh Fiat V1 record for transmit. No change to
  that apply logic; we drive it locally from the Chameleon scene instead of from a `SET_FOB 0x30`
  BLE-serial frame.
- **Honest limit (unchanged by this work):** full 48-bit key recovery depends on what the Chameleon
  can do (readable-page/password mode, known-key crypto-read, or the malleability crack). The direct
  BLE link removes the phone bridge; it does **not** add crack capability the Chameleon lacks. Keys
  stay flagged UNVERIFIED until round-tripped, exactly as the current path does. (Relates to the
  paused `project_valkyrie_cu_fob_autoapply` work.)

## What's left to the builder

- Exact scene names/transitions and view widgets (follow existing NFC-app scene patterns).
- Byte-level request/response structs per command (from `data_cmd.h` + handlers), pinned per task.
- Whether `chameleon_ble` lives under `lib/` or app-local (builder's call; app-local is simpler and
  keeps it out of the shared API surface).
- `auto` fit outcome and, if needed, the `auto` scope trim (Approach 4).

## Verification / review focus

- **Light-stack device:** entry must detect `!is_central_supported()` and refuse gracefully.
- **Chameleon with pairing enabled:** must detect (`GET_BLE_PAIRING_ENABLE`) and message, not hang.
- **Disconnect mid-operation / out of range:** command times out, UI recovers, advertising restored.
- **Write failure / declined status:** surfaced as failure, never a false success.
- **Notification fragmentation:** a response split across BLE notifications is reassembled before parse.
- **Hitag2→fob apply:** a key obtained from the Chameleon converts and applies through the existing
  `fiat_v1_from_cu` path and stays flagged UNVERIFIED until round-tripped; a failed read/crack never
  produces a bogus fob.
- **`auto` flash budget:** build must end below 0x080CE000.
```
