# Connect to Chameleon Ultra over BLE — Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:executing-plans (native, chosen) to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Add a "Connect to Chameleon Ultra" option in the Flipper NFC app that drives a Chameleon Ultra directly over BLE — status/slots, arm emulation, read→slot, write-tag, and a direct Hitag2→fob key path — with no ESP32/phone.

**Architecture:** Flipper is BLE central (reusing the hardware-proven `furi_ble/central` + the Chameleon NUS frame/LRC codec from the spike). A new app-local `chameleon_ble` client wraps transport + request/response. New NFC-app scenes provide the UI. The Hitag2→fob apply logic is factored out of `subghz_scene_fiat_v1_from_cu.c` into a shared helper both apps call. Flashes **radio-less** (Full BLE stack already installed).

**Tech Stack:** C (Flipper f7 firmware), FBT/SCons build in WSL Kali (`/home/mob/vkbuild`), host test harness under `test/`.

**Spec:** `docs/superpowers/specs/2026-12-11-chameleon-ble-nfc-design.md`

## Global Constraints

- Firmware must end **below 0x080CE000** (Full-stack SFSA, free-end 843776 B) in **both** `auto` and `gates`. Build: `./fbt COMPACT=1 DEBUG=0 VALKYRIE_VARIANT=<auto|gates>`.
- **Radio-less flashing only.** Never bundle a radio image or touch option bytes / FUS. The Full stack is installed; leave it.
- Runtime guard: scenes must check `furi_hal_bt_is_central_supported()` and refuse gracefully on a Light-stack device.
- BLE pairing assumed **off** (v1). If the Chameleon reports pairing enabled (`GET_BLE_PAIRING_ENABLE 1036`), show a clear message, don't hang.
- Stop advertising before scanning; restore on scene exit. One in-flight Chameleon command at a time.
- Chameleon command IDs/layouts are authoritative from the user's `cu-build` fork `data_cmd.h`. Each command pinned with a captured-frame test.
- Build-env gotchas: files written over `\\wsl.localhost` get CRLF — run `sed -i "s/\r$//"` on new source before building; in `wsl bash -c` use literal paths (no `$VAR`/`$(...)` nesting).
- Do not regress the existing NFC or SubGHz apps; the menu entry and shared-helper extraction are additive/behavior-preserving.

## Review Focus

- **Light-stack device:** entry/scene must detect `!is_central_supported()` and exit with a message, never attempt central. (Test: Task 2 guard unit/path.)
- **Chameleon with BLE pairing enabled:** detected via `GET_BLE_PAIRING_ENABLE` and messaged, not a hang. (Test: Task 3 status parse + guard.)
- **Disconnect / out-of-range mid-command:** exchange times out, UI recovers, advertising restored. (Test: Task 1 exchange timeout path.)
- **Write/command declined status (≠0x0068):** surfaced as failure, never false success. (Test: Task 1 response status check; Task 7 write path.)
- **Notification fragmentation:** a response split across BLE notifications reassembles before parse. (Test: Task 1 reassembly unit test.)

---

## Task 1: `chameleon_ble` client library (frame codec + transport + exchange)

**Files:**
- Create: `applications/main/nfc/helpers/chameleon_ble/chameleon_ble.c`
- Create: `applications/main/nfc/helpers/chameleon_ble/chameleon_ble.h`
- Create: `test/chameleon_ble/test_chameleon_frame.c`, `test/chameleon_ble/run.sh`

**Interfaces:**
- Produces:
  - `uint8_t chameleon_lrc(const uint8_t* b, size_t n);` // (0x100 - sum)&0xFF
  - `size_t chameleon_frame_encode(uint16_t cmd, const uint8_t* data, uint16_t len, uint8_t* out, size_t out_cap);`
  - `bool chameleon_frame_decode(const uint8_t* buf, size_t n, uint16_t* cmd, uint16_t* status, const uint8_t** data, uint16_t* len);`
  - `typedef struct ChameleonBle ChameleonBle;`
  - `ChameleonBle* chameleon_ble_alloc(void); void chameleon_ble_free(ChameleonBle*);`
  - `bool chameleon_ble_connect(ChameleonBle*, const uint8_t addr[6], uint8_t addr_type, uint32_t timeout_ms);`
  - `void chameleon_ble_disconnect(ChameleonBle*);`
  - `bool chameleon_ble_exchange(ChameleonBle*, uint16_t cmd, const uint8_t* req, uint16_t req_len, uint16_t* out_status, uint8_t* resp, uint16_t resp_cap, uint16_t* resp_len, uint32_t timeout_ms);` // write cmd, reassemble notifications until a full frame for `cmd`, or timeout

- [ ] **Step 1: Write failing host test** `test/chameleon_ble/test_chameleon_frame.c` with:
  - `test_lrc_known`: `chameleon_lrc` over `{0x11}` == `0xEF`; over the 8 header bytes of GET_APP_VERSION == `0x15`.
  - `test_encode_get_app_version`: `chameleon_frame_encode(1000,NULL,0,...)` yields `11 EF 03 E8 00 00 00 00 15 00`.
  - `test_decode_version_resp`: decode `11 EF 03 E8 00 68 00 02 AB 02 03 FB` → cmd 1000, status 0x0068, len 2, data `{0x02,0x03}`.
  - `test_decode_rejects_bad_lrc`: a frame with a corrupted data-lrc fails decode.
- [ ] **Step 2: Run, verify it fails to compile/link** (`bash test/chameleon_ble/run.sh`; Expected: FAIL — functions undefined).
- [ ] **Step 3: Implement codec** (`chameleon_lrc`, `chameleon_frame_encode`, `chameleon_frame_decode`) in `chameleon_ble.c`, porting the proven spike logic. Pure functions, no Furi deps, so the host test links them directly.
- [ ] **Step 4: Run host test** (Expected: PASS).
- [ ] **Step 5: Implement transport** (`alloc/free/connect/disconnect/exchange`) over `furi_ble/central` (scan handled by caller in Task 2; connect takes an addr). `exchange`: `stop`-safe, sets a notify callback that appends into a reassembly buffer, writes the request to NUS RX, waits on a semaphore for a complete decodable frame matching `cmd`, returns status+data or times out. NUS UUIDs (LE) as in the spike.
- [ ] **Step 6: Build gates to confirm it compiles into firmware** (`./fbt COMPACT=1 DEBUG=0 VALKYRIE_VARIANT=gates`; Expected: exit 0, FBT ERRORS=0). (Transport is device-verified in later tasks.)
- [ ] **Step 7: Commit** (`feat(nfc): chameleon BLE client — frame codec + transport`).

## Task 2: NFC menu entry + scan/connect scene (+ auto flash-fit check)

**Files:**
- Modify: `applications/main/nfc/scenes/nfc_scene_start.c` (add `SubmenuIndexChameleon` + item + handler)
- Modify: `applications/main/nfc/scenes/nfc_scene_config.h` (register `NfcSceneChameleonScan`, `NfcSceneChameleonMenu`)
- Create: `applications/main/nfc/scenes/nfc_scene_chameleon_scan.c`
- Modify: NFC app context struct header to hold a `ChameleonBle*` + selected-device state.

**Interfaces:**
- Consumes: Task 1 `chameleon_ble_alloc/connect`, and `furi_ble/central` scan (`ble_central_scan_start/stop`, `ble_central_adv_find`).
- Produces: a connected `ChameleonBle*` in NFC app context; transitions to `NfcSceneChameleonMenu` on connect.

- [ ] **Step 1: Add the menu entry.** Insert `SubmenuIndexChameleon` and `submenu_add_item(..., "Connect to Chameleon Ultra", ...)` in `nfc_scene_start.c`; on select, if `!furi_hal_bt_is_central_supported()` show a "Requires Full BLE stack" popup and return; else go to `NfcSceneChameleonScan`.
- [ ] **Step 2: Implement scan scene.** Stop advertising; scan ~6 s; list devices advertising NUS service UUID or named `ChameleonUltra` (spike filter); on select, `chameleon_ble_connect`; on success → `NfcSceneChameleonMenu`; on failure → error popup. On scene exit: scan stop, disconnect if not connected, restore advertising.
- [ ] **Step 3: Register scenes** in `nfc_scene_config.h` (scan + a placeholder menu scene that just shows "Connected" for now).
- [ ] **Step 4: Normalize line endings + build BOTH variants.** `sed -i "s/\r$//"` new files. Build `gates` then `auto`. Expected: both exit 0, FBT ERRORS=0.
- [ ] **Step 5: FLASH-FIT CHECK (gating).** Record `firmware.bin` end address for both variants vs 0x080CE000 via the copro load-addr math (end = 0x08000000 + size). Expected: both < 843776 B used. **Ruling point:** if `auto` overruns, apply the Approach-4 trim from the spec (drop lowest-priority capabilities from `auto` via a build-time guard) and ledger the cut line. `gates` must fit the full feature.
- [ ] **Step 6: On-device smoke** (user's CU powered/advertising): flash gates radio-less package, open NFC → Connect to Chameleon Ultra, confirm it lists `ChameleonUltra` and connects. Record result in ledger.
- [ ] **Step 7: Commit** (`feat(nfc): chameleon connect scene + menu entry; auto fit check`).

## Task 3: Connected hub + Status + Slots (Capability 1)

**Files:**
- Create: `applications/main/nfc/scenes/nfc_scene_chameleon_menu.c` (hub: Status/Slots/Arm/Read→Slot/Write Tag/Hitag2→Fob/Disconnect)
- Create: `nfc_scene_chameleon_status.c`, `nfc_scene_chameleon_slots.c`
- Modify: `nfc_scene_config.h`

**Interfaces:**
- Consumes: Task 1 `chameleon_ble_exchange`.
- Produces: slot list state (index, tag type, enabled, nick) reused by Arm/Read/Write.

- [ ] **Step 1:** Status scene issues `GET_APP_VERSION 1000`, `GET_GIT_VERSION 1017`, `GET_DEVICE_MODEL 1033`, `GET_BATTERY_INFO 1025`, `GET_ACTIVE_SLOT 1018`, `GET_BLE_PAIRING_ENABLE 1036`; render a text box. If pairing enabled, show the not-supported note.
- [ ] **Step 2:** Slots scene issues `GET_SLOT_INFO 1019` + `GET_ENABLED_SLOTS 1023` + `GET_ALL_SLOT_NICKS 1038`; render a submenu of 8 slots (tag type + nick + enabled mark). Byte layouts pinned from `data_cmd.h`/handlers; add a captured-frame decode assertion in a small host test if the layout is non-trivial.
- [ ] **Step 3:** Hub scene wires the six actions to their scenes; Disconnect tears down and returns to start.
- [ ] **Step 4:** `sed`, build gates+auto, Expected exit 0.
- [ ] **Step 5:** On-device: open Status and Slots against the CU; confirm versions/battery/slots match what the CU shows. Ledger.
- [ ] **Step 6: Commit** (`feat(nfc): chameleon status + slots`).

## Task 4: Arm emulation (Capability 2)

**Files:** Modify `nfc_scene_chameleon_slots.c` (add "Arm this slot" action) or a small `nfc_scene_chameleon_arm` path.

- [ ] **Step 1:** From a selected slot: `SET_ACTIVE_SLOT 1003` → `CHANGE_DEVICE_MODE 1001` (tag/emulation) → `SLOT_DATA_CONFIG_SAVE 1009`; confirm each `status==0x0068`; show success/failure.
- [ ] **Step 2:** Build gates+auto (Expected exit 0).
- [ ] **Step 3:** On-device: arm a known slot, confirm the CU enters emulation of it. Ledger.
- [ ] **Step 4: Commit** (`feat(nfc): chameleon arm emulation`).

## Task 5: Read→slot — LF EM410x + HF 14443-A UID (Capability 3a)

**Files:** Create `nfc_scene_chameleon_read.c`; modify `nfc_scene_config.h`.

- [ ] **Step 1:** Read scene offers HF/LF. LF: `EM410X_SCAN 3000` → on success pick target slot → `EM410X_SET_EMU_ID 5000`. HF: `HF14A_SCAN 2000` (UID/ATQA/SAK) → `HF14A_SET_ANTI_COLL_DATA 4001` into target slot. Confirm statuses; show the scanned ID before writing to slot.
- [ ] **Step 2:** Build gates+auto (Expected exit 0).
- [ ] **Step 3:** On-device: read a real EM410x fob and a 14443-A card, push each to a slot, arm, and confirm emulation round-trips. Ledger.
- [ ] **Step 4: Commit** (`feat(nfc): chameleon read→slot EM410x + 14443A UID`).

## Task 6: Read→slot — Ultralight/NTAG + MIFARE Classic (UID-level) (Capability 3b)

**Files:** Modify `nfc_scene_chameleon_read.c`.

- [ ] **Step 1:** Ultralight/NTAG: after `HF14A_SCAN`, set emu pages via `MF0_NTAG_WRITE_EMU_PAGE_DATA 4022` (+ UID magic via `MF0_NTAG_SET_UID_MAGIC_MODE 4020` if needed). MIFARE Classic (UID-level): set slot tag type Classic + `HF14A_SET_ANTI_COLL_DATA 4001`; blocks left default (full-clone deferred per spec).
- [ ] **Step 2:** Build gates+auto (Expected exit 0).
- [ ] **Step 3:** On-device: read an NTAG and a Classic card, confirm UID-level emulation. Ledger.
- [ ] **Step 4: Commit** (`feat(nfc): chameleon read→slot UL/NTAG + classic UID`).

## Task 7: Write tag — EM410x→T5577 + MIFARE Classic block-write (Capability 4)

**Files:** Create `nfc_scene_chameleon_write.c`; modify config. Reuse NFC app's key-input widget for the Classic key.

- [ ] **Step 1:** LF: `EM410X_WRITE_TO_T55XX 3001` (source = a slot's EM id or a just-scanned id). HF Classic: prompt for a 6-byte key (hex input), `MF1_AUTH_ONE_KEY_BLOCK 2007` then `MF1_WRITE_ONE_BLOCK 2009` for the target block(s). **Every write checks `status==0x0068`; a non-success status is shown as a failure, never "done".**
- [ ] **Step 2:** Build gates+auto (Expected exit 0).
- [ ] **Step 3:** On-device: write EM410x to a T5577 blank and a Classic block to a magic card; verify by reading back. Ledger.
- [ ] **Step 4: Commit** (`feat(nfc): chameleon write tag EM410x/T55xx + classic block`).

## Task 8: Hitag2 read/crack over BLE + KeyConvert port (Capability 5a)

**Files:**
- Create: `applications/main/nfc/helpers/chameleon_ble/hitag2_keyconvert.c/.h`
- Create: `test/chameleon_ble/test_keyconvert.c` (+ extend run.sh)
- Create: `nfc_scene_chameleon_hitag2.c`; modify config.

**Interfaces:**
- Produces: `bool hitag2_key_from_pages(const uint8_t pages[32], uint32_t* uid, uint8_t key_out[6]);` (the APK `KeyConvert` logic in C).

- [ ] **Step 1: Write failing host test** `test_keyconvert.c` using the known vectors from `valkyrie-apk .../KeyConvertTest.kt` (copy the input pages → expected uid+key). Expected: FAIL (undefined).
- [ ] **Step 2: Port `KeyConvert`** from Kotlin to C in `hitag2_keyconvert.c`. Expected host test PASS.
- [ ] **Step 3: Hitag2 scene** issues `LF_HITAG2_READ 3034` (password mode), `LF_HITAG2_CRYPTO_READ 3045` (known key), or `LF_HITAG2_CRACK 3047` (malleability); obtains 8 pages; runs `hitag2_key_from_pages`; shows UID + key (flagged UNVERIFIED). Handle "crack failed / no key" explicitly (no bogus result).
- [ ] **Step 4:** `sed`, build gates+auto (Expected exit 0).
- [ ] **Step 5:** On-device: read a real Fiat Hitag2 fob, confirm the recovered pages/key match the APK path for the same fob. Ledger.
- [ ] **Step 6: Commit** (`feat(nfc): chameleon hitag2 read/crack + keyconvert port`).

## Task 9: Hitag2→fob apply — shared helper extraction (Capability 5b)

**Files:**
- Create: `lib/subghz/protocols/fiat_v1_fob_apply.c/.h` (shared helper)
- Modify: `applications/main/subghz/scenes/subghz_scene_fiat_v1_from_cu.c` to call the helper (behavior-preserving refactor)
- Modify: `nfc_scene_chameleon_hitag2.c` to call the helper after a successful key recovery

**Interfaces:**
- Produces: `bool fiat_v1_fob_apply(uint32_t uid, uint8_t button, const uint8_t key[6], FlipperFormat* loaded_or_null);` — saves to `hitag2_key_db`, patches the loaded capture if UID matches, else synthesizes a fresh Fiat V1 record; returns a transmittable `fff`/result.

- [ ] **Step 1:** Extract the key-cache + synth/patch logic (currently static in `subghz_scene_fiat_v1_from_cu.c`: `fiat_cu_synth`, the `hitag2_key_db_save_key` + `flipper_format_insert_or_update_hex` path) into `fiat_v1_fob_apply.c` with the interface above. No behavior change.
- [ ] **Step 2:** Repoint `subghz_scene_fiat_v1_from_cu.c` at the helper; build gates. Expected: exit 0 and the existing APK→fob path still works (regression check on-device if feasible, else code review).
- [ ] **Step 3:** Wire the Hitag2 scene: after Task 8 recovers `{uid,button,key}`, call `fiat_v1_fob_apply`, cache keyed, offer "send to SubGHz / saved" per the existing path. Keys stay UNVERIFIED until round-tripped.
- [ ] **Step 4:** Build gates+auto (Expected exit 0).
- [ ] **Step 5:** On-device: recover a Fiat fob key fully over BLE (no phone), apply, and round-trip-transmit; confirm it matches the APK-bridge result. Ledger.
- [ ] **Step 6: Commit** (`feat(nfc): direct hitag2→fob apply, shared helper`).

## Task 10: Finalize variants + size report + archive

- [ ] **Step 1:** Final build of BOTH `gates` and `auto`; confirm both end < 0x080CE000; record the `auto` cut line (if any) decided in Task 2.
- [ ] **Step 2:** Rebuild the flashable/ radio-less update packages for both variants (no `--radio`); verify the manifest has **no** Radio line.
- [ ] **Step 3:** Archive shared-fw changes (the `lib/subghz` helper) to `OneDrive\Desktop\core firmware changes` per house rule.
- [ ] **Step 4:** Update memory: full BLE stack installed + Chameleon-BLE NFC feature; link `project_valkyrie_cu_fob_autoapply` (phone bridge now optional).
- [ ] **Step 5: Commit** (`chore(nfc): finalize chameleon-ble variants + packages`).

---

## Notes on verification method

Pure logic (frame codec, KeyConvert, non-trivial response layouts) is host-tested TDD under `test/`. BLE/transport/command behavior cannot be host-tested; those steps verify by (a) clean build of both variants and (b) an on-device smoke against the user's real Chameleon Ultra + real tags (the user has a Classic card, magic HF tag, T5577, EM410x, and a Fiat Hitag2 fob). On-device results are recorded in the ledger per task; a task touching device behavior is not complete until its on-device check is ledgered.
