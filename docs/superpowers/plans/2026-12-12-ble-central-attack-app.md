# BLE Central Attack App Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** A unified on-device "BLE Central" Valkyrie app that scans, connects to, enumerates, and reads/writes/subscribes/fuzzes any BLE peripheral's GATT, with a data-driven profile layer that recognizes common public device classes.

**Architecture:** Pure, host-testable C layers (GATT-tree model, advertising-data walker, profile match table, capture formatter) with no furi/stack dependency, wrapped by a furi worker-thread engine over the existing `furi_ble/central.h`, driven by a scene-based GUI app. No changes to the BLE glue or firmware API.

**Tech Stack:** Flipper F7 fap, C, furi, gui scene_manager/view_dispatcher, `targets/f7/ble_glue/furi_ble/central.h` (central/GATT client). Host tests: gcc under `test/<name>/`.

**Spec:** `docs/superpowers/specs/2026-12-12-ble-central-attack-app-design.md`

## Global Constraints

- **Full BLE radio stack only.** Every `ble_central_*` call returns a controller error on Light; the app must gate at entry via `furi_hal_bt_is_central_supported()` and show a clear "needs Full BLE stack" screen.
- **Just Works pairing only** — no passkey/OOB. Protected characteristics will not read/write; surface this honestly per device, never present a locked characteristic as a failed attack.
- **Scanning stops advertising** (controller fails scan with `0x92` while advertising). Stop advertising before scan; call `furi_hal_bt_start_advertising()` on app exit (can't query prior state — `is_advertising` not exported).
- **BLE event-thread callbacks must be short, non-blocking, must not call central APIs, must not print.** Buffer in callback; render/act from the UI/worker thread.
- **One outstanding GATT procedure at a time**; central calls block with a timeout and must run off the GUI thread (worker thread).
- **Pure layers use plain C only** (no FuriString/furi types) so they are host-testable; furi/gui lives only in the engine and scenes.
- App placement: external fap under `applications/system/ble_central/` (ships in `.tgz` resources, both variants). Authorized use on the user's own hardware; no new flag.

## Review Focus

- **Light-stack entry:** launching on a Light-stack device must show the gate screen, not crash or hang on a failing central call. → test added in Task 6 (gate predicate) + on-device check.
- **Scan/advertise coexistence:** starting a scan while the BLE-serial/qFlipper peripheral link is active must not drop that link, and exit must restore advertising. → on-device check in Task 7 / Task 11.
- **Oversized ATT values:** a characteristic value longer than the read buffer / MTU must truncate cleanly, not overflow. → test added in Task 1 (model `set_value` truncation) + Task 5 read path.
- **Malformed advertising data:** an AD record whose length runs past the payload end must not read out of bounds. → test added in Task 2 (adv walker bounds).
- **Profile false-match:** a device that merely contains a common service must not be mislabeled as a specific tracker/keyfob when the signature is ambiguous; generic wins only when nothing specific matches. → test added in Task 3 (match precedence).

---

### Task 1: GATT-tree model (`bce_model`, pure)

**Files:**
- Create: `applications/system/ble_central/engine/bce_model.h`
- Create: `applications/system/ble_central/engine/bce_model.c`
- Test: `test/ble_central_model/bce_model_test.c`, `test/ble_central_model/run.sh`

**Interfaces:**
- Produces:
  - `typedef struct BceDevice BceDevice; typedef struct BceService BceService; typedef struct BceCharacteristic BceCharacteristic;`
  - `BceDevice* bce_device_alloc(const uint8_t addr[6], uint8_t addr_type);`
  - `void bce_device_free(BceDevice* d);`
  - `BceService* bce_device_add_service(BceDevice* d, uint16_t start, uint16_t end, const uint8_t* uuid, uint8_t uuid_len);`
  - `BceCharacteristic* bce_service_add_char(BceService* s, uint16_t value_handle, uint8_t props, const uint8_t* uuid, uint8_t uuid_len);`
  - `void bce_char_set_value(BceCharacteristic* c, const uint8_t* data, uint8_t len);` (truncates to `BCE_CHAR_VALUE_MAX`)
  - `size_t bce_device_service_count(const BceDevice* d);` `BceService* bce_device_service_at(const BceDevice* d, size_t i);` `size_t bce_service_char_count(const BceService* s);` `BceCharacteristic* bce_service_char_at(const BceService* s, size_t i);`
  - accessors: `bce_char_value(c, uint8_t* out_len)`, `bce_char_props(c)`, `bce_char_value_handle(c)`, `bce_char_cccd_handle(c)`, `bce_char_set_cccd(c, handle)`.
  - `#define BCE_CHAR_VALUE_MAX 244`

- [ ] **Step 1: Write failing tests** in `bce_model_test.c`:
  - `test_add_service_and_char_roundtrip` — alloc device, add 2 services, add chars, assert counts and that `service_at`/`char_at` return them with matching handles/uuids.
  - `test_set_value_truncates` — `bce_char_set_value` with len > `BCE_CHAR_VALUE_MAX`; assert stored `out_len == BCE_CHAR_VALUE_MAX` and first bytes preserved.
  - `test_free_releases_all` — alloc with services+chars+values, `bce_device_free`; run under no-leak expectation (valgrind optional; at minimum no double-free/crash).
- [ ] **Step 2: Run tests, verify they fail** — `bash test/ble_central_model/run.sh`; Expected: FAIL (undefined functions).
- [ ] **Step 3: Implement `bce_model.c/.h`** — plain C, dynamic arrays (realloc growth) of services/chars; value stored in a fixed `uint8_t[BCE_CHAR_VALUE_MAX]` + length.
- [ ] **Step 4: Run tests, verify pass** — Expected: PASS, no warnings.
- [ ] **Step 5: Commit** — `git add applications/system/ble_central/engine/bce_model.* test/ble_central_model/ && git commit -m "feat(ble_central): pure GATT-tree model"`

---

### Task 2: Advertising-data walker (`bce_adv`, pure)

**Files:**
- Create: `applications/system/ble_central/engine/bce_adv.h`, `bce_adv.c`
- Test: `test/ble_central_adv/bce_adv_test.c`, `run.sh`

**Interfaces:**
- Consumes: `BleCentralAdvReport` from `targets/f7/ble_glue/furi_ble/central.h` (struct is pure; include header, do not link `central.c`).
- Produces:
  - `bool bce_adv_find(const uint8_t* data, uint8_t len, uint8_t ad_type, const uint8_t** out_val, uint8_t* out_len);`
  - `bool bce_adv_get_name(const BleCentralAdvReport* r, char* out, size_t out_size);` (handles 0x08/0x09)
  - `bool bce_adv_has_service16(const BleCentralAdvReport* r, uint16_t uuid);` (walks 0x02/0x03 lists)
  - `bool bce_adv_get_mfg_data(const BleCentralAdvReport* r, const uint8_t** out, uint8_t* out_len);` (0xFF)
  - `bool bce_adv_get_service_data16(const BleCentralAdvReport* r, uint16_t* out_uuid, const uint8_t** out, uint8_t* out_len);` (0x16)

- [ ] **Step 1: Write failing tests:**
  - `test_find_present_and_absent` — build a byte buffer of `[len][type][val...]` records; assert `bce_adv_find` returns the value for a present type and false for an absent one.
  - `test_malformed_length_no_overread` — final record claims a length past buffer end; assert `bce_adv_find` returns false and does not read past `len` (bound the buffer so an overread would be detectable; keep the record count correct otherwise).
  - `test_get_name` and `test_has_service16` against synthetic reports.
- [ ] **Step 2: Run, verify fail.**
- [ ] **Step 3: Implement** — single `[length][type][value]` loop with `i + 1 + record_len <= len` guard; the typed helpers call `bce_adv_find`.
- [ ] **Step 4: Run, verify pass.**
- [ ] **Step 5: Commit** — `"feat(ble_central): pure advertising-data walker"`

---

### Task 3: Profile match table (`bce_profiles`, pure match side)

**Files:**
- Create: `applications/system/ble_central/profiles/bce_profiles.h`, `bce_profiles.c`
- Test: `test/ble_central_profiles/bce_profiles_test.c`, `run.sh`

**Interfaces:**
- Consumes: `bce_adv_*` (Task 2), `BleCentralAdvReport`.
- Produces:
  - `typedef enum { BceClassGeneric, BceClassSigService, BceClassNordicUart, BceClassFindMyTracker, BceClassCommandEndpoint } BceProfileClass;`
  - `typedef struct { const char* name; BceProfileClass klass; bool (*match)(const BleCentralAdvReport* r); } BceProfile;`
  - `const BceProfile* bce_profile_identify(const BleCentralAdvReport* r);` — returns the first table entry whose `match` is true, else the generic entry (never NULL).
  - `const char* bce_profile_name_for(const BleCentralAdvReport* r);`
- The table is ordered **specific → generic**; `build_menu` is NOT here (lives in the scene layer, keyed by `klass`).

- [ ] **Step 1: Write failing tests:**
  - `test_nordic_uart_match` — report advertising NUS 128-bit service UUID → name contains "Nordic UART", `klass == BceClassNordicUart`.
  - `test_findmy_tracker_match` — report with the public Find-My / Tile service-data or manufacturer signature → `BceClassFindMyTracker`.
  - `test_generic_fallback` — empty/plain report → `BceClassGeneric`, non-NULL.
  - `test_precedence_specific_wins` — report that both carries a generic command-looking service AND the NUS UUID → returns NUS (specific), not the generic command endpoint.
- [ ] **Step 2: Run, verify fail.**
- [ ] **Step 3: Implement** — seed entries: SIG services (Device Info 0x180A, Battery 0x180F, HID 0x1812, Heart Rate 0x180D), Nordic UART (6E400001-… base), Find-My/Tile public signatures, a `BceClassCommandEndpoint` heuristic (adv names/flags suggesting a lockable endpoint), and the trailing generic entry.
- [ ] **Step 4: Run, verify pass.**
- [ ] **Step 5: Commit** — `"feat(ble_central): data-driven profile match table"`

---

### Task 4: Capture formatter (`bce_capture`, pure)

**Files:**
- Create: `applications/system/ble_central/engine/bce_capture.h`, `bce_capture.c`
- Test: `test/ble_central_capture/bce_capture_test.c`, `run.sh`

**Interfaces:**
- Consumes: `BceDevice` (Task 1).
- Produces:
  - `size_t bce_capture_format(const BceDevice* d, const char* profile_name, char* out, size_t out_size);` — human-readable text: header (addr, name, profile, rssi), then per service `uuid [start-end]`, per char `handle props-flags uuid` + hex of cached value. Returns bytes written (excl. NUL), truncates to `out_size`.

- [ ] **Step 1: Write failing tests:**
  - `test_format_contains_device_and_chars` — build a device with 1 service + 2 chars (one with a cached value) → assert output contains the address, the profile name, both char handles, and the hex of the value.
  - `test_format_truncates` — tiny `out_size` → returns `< out_size`, NUL-terminated, no overflow.
- [ ] **Step 2: Run, verify fail.**
- [ ] **Step 3: Implement** — `snprintf` accumulation with remaining-size tracking.
- [ ] **Step 4: Run, verify pass.**
- [ ] **Step 5: Commit** — `"feat(ble_central): capture formatter"`

---

### Task 5: Worker-thread engine (`bce_engine`, on-device)

**Files:**
- Create: `applications/system/ble_central/engine/bce_engine.h`, `bce_engine.c`

**Interfaces:**
- Consumes: `furi_ble/central.h`, `bce_model` (Task 1), `bce_adv` (Task 2).
- Produces:
  - `BceEngine* bce_engine_alloc(void); void bce_engine_free(BceEngine*);` (calls `ble_central_init` on alloc; on free: disconnect, scan-stop, `ble_central_deinit` with bounded retry, then `furi_hal_bt_start_advertising`).
  - `bool bce_engine_stack_ok(void);` wraps `furi_hal_bt_is_central_supported()`.
  - Scan: `void bce_engine_scan_start(BceEngine*)` / `_stop` — stops advertising, drains adv reports into a thread-safe de-duplicated list (keyed by addr; primary vs scan-rsp merged per `BLE_CENTRAL_EVT_SCAN_RSP`); `size_t bce_engine_device_count`, snapshot accessor returning `{addr, addr_type, name, rssi, profile_name}`.
  - Connect/enumerate: `bool bce_engine_connect(BceEngine*, const uint8_t addr[6], uint8_t type)` → runs on worker, exchanges MTU, enumerates services + characteristics into a `BceDevice`; `const BceDevice* bce_engine_device(BceEngine*)`.
  - Ops: `bce_engine_read(value_handle)`, `bce_engine_write(value_handle, data, len, with_response)`, `bce_engine_subscribe/unsubscribe(cccd_handle)`, each posting a command to the worker and returning status; notification log buffer with `bce_engine_notify_count` / `_at`.
  - Event/status callback to the app: `void bce_engine_set_event_cb(BceEngine*, void (*cb)(void* ctx), void* ctx)` fired when state changes so scenes can refresh.
- All central-API calls run only on the worker thread; adv/notify stack callbacks only enqueue.

- [ ] **Step 1:** Implement engine: worker `FuriThread`, a command queue (`FuriMessageQueue`), scan-report queue, and the `BceDevice` built via `bce_model`. Scan callback and notify callback copy into queues only. Enumerate uses `ble_central_enumerate_services` then `_characteristics` per service, populating the model; truncate reads to `BCE_CHAR_VALUE_MAX`.
- [ ] **Step 2:** Build the firmware API check only (engine compiles against the fap SDK). Run: `bash fbt COMPACT=1 DEBUG=0 VALKYRIE_VARIANT=gates fap_ble_central` after Task 6 adds the manifest; for this task, verify it compiles as part of Task 6's build. (No host unit test — pure logic lives in Tasks 1–4; this layer is integration-verified on hardware in Task 11.)
- [ ] **Step 3: Commit** — `"feat(ble_central): worker-thread engine over furi_ble central"`

---

### Task 6: App scaffold + Full-stack gate scene

**Files:**
- Create: `applications/system/ble_central/application.fam`, `ble_central_app.c`, `ble_central_app.h`, `ble_central_app_i.h`, `scenes/ble_central_scene.c/.h/.config` (scene registry), `scenes/ble_central_scene_gate.c`, `icons/` (10px app icon)
- Test: `test/ble_central_gate/bce_gate_test.c`, `run.sh`

**Interfaces:**
- Consumes: `bce_engine_stack_ok` (Task 5).
- Produces: `BleCentralApp` struct (gui, view_dispatcher, scene_manager, `BceEngine*`, shared widgets); scene enum; entry point `ble_central_app(void*)`.
- Pure predicate for the gate (so it is unit-tested): `bool bce_gate_should_block(bool stack_ok)` in `ble_central_app_i.h` → `return !stack_ok;`

- [ ] **Step 1: Write failing test** `test_gate_blocks_on_light` — `bce_gate_should_block(false)==true`, `bce_gate_should_block(true)==false`.
- [ ] **Step 2: Run, verify fail.**
- [ ] **Step 3: Implement** scaffold: manifest (`appid="ble_central"`, `apptype=FlipperAppType.EXTERNAL`, `targets=["f7"]`, category "Bluetooth"), app alloc/free (alloc engine, if `!stack_ok` start on gate scene showing a Widget "Needs Full BLE stack" + exit), scene manager wiring. Gate scene uses a `Widget`.
- [ ] **Step 4:** Run test (PASS) and build the fap: `bash fbt COMPACT=1 DEBUG=0 VALKYRIE_VARIANT=gates fap_ble_central`; Expected: builds `.extapps/ble_central.fap`.
- [ ] **Step 5: Commit** — `"feat(ble_central): app scaffold + Full-stack gate"`

---

### Task 7: Scan scene

**Files:**
- Create: `scenes/ble_central_scene_scan.c`; add to scene config.
- Modify: `ble_central_app.c` (route gate→scan when stack ok).

**Interfaces:**
- Consumes: engine scan API (Task 5), `bce_profile_name_for` tags (Task 3).

- [ ] **Step 1:** Implement a `Submenu`/custom list view: on enter `bce_engine_scan_start`; engine event cb repopulates rows `"<name|addr>  <rssi>  [<profile>]"`; a config item toggles a text filter; selecting a device stops scan (restores advertising) and moves to the device scene with the chosen address.
- [ ] **Step 2:** Build the fap (`fap_ble_central`), verify it compiles.
- [ ] **Step 3:** On-device (hex, Full stack): launch, confirm nearby devices (e.g. a phone, a band) appear with RSSI and profile tags, list updates live. Record result.
- [ ] **Step 4: Commit** — `"feat(ble_central): live scan scene"`

---

### Task 8: Device scene (connect / MTU / route)

**Files:**
- Create: `scenes/ble_central_scene_device.c`; add to config.

**Interfaces:**
- Consumes: `bce_engine_connect`, `bce_engine_device`, profile `klass` (Task 3).

- [ ] **Step 1:** On enter, `bce_engine_connect` on the worker (show a "Connecting…" state via Loading view); on success show a menu: **Explore GATT**, **Profile actions** (only when `klass != BceClassGeneric`), **Capture**, **Disconnect**. On Just-Works-rejected/secure-pairing failure, show the honest "secure pairing — map only" message and still allow Explore (enumeration without reads).
- [ ] **Step 2:** Build fap, verify compiles.
- [ ] **Step 3:** On-device: connect to a device, confirm MTU exchange + menu; disconnect returns to scan. Record result.
- [ ] **Step 4: Commit** — `"feat(ble_central): device connect + routing scene"`

---

### Task 9: Explore scenes (services → chars → detail)

**Files:**
- Create: `scenes/ble_central_scene_services.c`, `scenes/ble_central_scene_chars.c`, `scenes/ble_central_scene_char.c`; add to config.

**Interfaces:**
- Consumes: `bce_engine_device` tree (Task 5/1), `bce_engine_read/write/subscribe/unsubscribe`, notify log.

- [ ] **Step 1:** Services scene lists `bce_device_service_at` (uuid + handle range). Selecting → chars scene lists chars with property flags (R/W/N/I icons). Selecting → char detail: **Read** (hex+ascii view of cached value), **Write** (byte_input hex editor → `bce_engine_write`, with/without response per properties), **Subscribe** (if CCCD) → live notification log view, **Fuzz** (opt-in: rate-limited incremental/random writes within the value length, visible log; never automatic).
- [ ] **Step 2:** Build fap, verify compiles.
- [ ] **Step 3:** On-device: enumerate a known device, read Device Information strings + Battery Level, subscribe to a notifying characteristic and see notifications logged. Record result (this is the integration proof for Task 5's engine).
- [ ] **Step 4: Commit** — `"feat(ble_central): GATT explore + read/write/subscribe/fuzz"`

---

### Task 10: Capture scene (save to SD)

**Files:**
- Create: `scenes/ble_central_scene_capture.c`; add to config.

**Interfaces:**
- Consumes: `bce_capture_format` (Task 4), `bce_engine_device`, `storage`.

- [ ] **Step 1:** On enter, format the connected device via `bce_capture_format` and write to `/ext/apps_data/ble_central/<addr>-<timestamp>.txt` (create dir if absent); show the saved path. Also write a minimal machine-readable sidecar (`.gatt`) with the same data for the APK.
- [ ] **Step 2:** Build fap, verify compiles.
- [ ] **Step 3:** On-device: capture a connected device, confirm the file exists on SD with the adv + GATT map + read values. Record result.
- [ ] **Step 4: Commit** — `"feat(ble_central): SD capture of adv + GATT map"`

---

### Task 11: Profile menus + end-to-end hardware verification

**Files:**
- Create: `profiles/bce_profile_menus.c` (build_menu per `klass`), `profiles/bce_profile_menus.h`; wire into device scene.

**Interfaces:**
- Consumes: profile `klass` (Task 3), engine ops (Task 5).

- [ ] **Step 1:** Implement per-class canned menus keyed by `klass`: SIG-service (one-tap read of Device Info + Battery), Nordic-UART (open RX/TX, subscribe TX, send bytes to RX), Find-My tracker (enumerate + read identifying fields), Command-endpoint (list writable/notify chars as candidate command endpoints with guided write). Each reuses the engine ops; no device-specific hardcoding.
- [ ] **Step 2:** Build both variants: `bash fbt COMPACT=1 DEBUG=0 VALKYRIE_VARIANT=gates fap_ble_central` and `=auto`; verify both produce `ble_central.fap`.
- [ ] **Step 3: Full on-device run (hex, Full stack):** scan → connect to a real device → profile menu action → explore read/subscribe → capture to SD, while a BLE-serial/qFlipper link is active, confirming that link is not dropped and advertising is restored on exit. Record the run.
- [ ] **Step 4: Commit** — `"feat(ble_central): profile menus + verified end-to-end"`

---

## Deploy / release (after Task 11)

- [ ] Rebuild the flashable release set (`repackage_release.sh`) so `ble_central.fap` ships in both variants' `.tgz`, update `flashable/`, and refresh the `flashable-latest` Release (per `project_valkyrie_flashable_bins`). Push to `main`.
