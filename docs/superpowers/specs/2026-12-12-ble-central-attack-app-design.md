# BLE Central Attack App — design

**Status:** draft for approval
**Date:** 2026-12-12
**Target:** valkyrie-fw, Flipper F7, **Full BLE radio stack only** (hex = `radio_stack_type 1`)

## Intent / why

The firmware gained a full `furi_ble` central/GATT-client layer (scan, connect,
MTU, enumerate services + characteristics, find/subscribe CCCD, read, write
with/without response, notify callbacks). Today its only consumer is the
Chameleon-over-BLE helper. The user wants to turn that latent capability into a
first-class **offensive BLE toolkit** on their own authorized hardware —
covering a general "connect to anything and manipulate its GATT" workflow **and**
device-class-specific attacks (car keyfobs/RKE, smart locks, trackers). ("All of
the above.")

The existing `evil_ble` / `ble_killer` apps are **ESP32-UART offload** tools and
do not touch the native stack; they stay as-is and are complementary. This is
net-new native work.

## Goals

- A single on-device app ("BLE Central", system/main app) that exposes the native
  central/GATT primitives interactively: scan → pick device → connect →
  enumerate services/characteristics → read / write / subscribe / hex-edit / fuzz
  any characteristic.
- A **target-profile framework**: a profile recognizes a device from its
  advertising data / service UUIDs and surfaces canned, named actions, reusing
  the generic engine underneath.
- Ship an initial set of profiles proving each requested class:
  - **Universal** — Device Information + Battery readout (works on almost any
    peer; proves the enumerate+read path).
  - **Keyfob / RKE** — recognize the user's BLE automotive targets (KeyDIY,
    Pandora families already in memory), connect, dump the GATT layout and
    capture the key-exchange characteristic traffic for offline analysis with the
    existing crypto tooling.
  - **Lock / tracker** — recognize common consumer classes, enumerate, and probe
    the candidate auth/unlock/command characteristics (read + guided write).
- Findings are savable to SD (a per-device capture: adv data, full GATT map,
  read values, notification log) for offline work and for the APK companion.

## Non-goals

- No changes to the `furi_ble` central/GATT glue or the BLE stack. If a primitive
  is genuinely missing, that is a separate, flagged change — not folded in here.
- Not a replacement for `evil_ble`/`ble_killer` (ESP offload) or `BLE_SPAM`
  (advertising). This app is central-role only.
- No CLI/APK surface in v1 (that is Approach C, a later add-on once the engine is
  proven). **My call** — keeps v1 scoped to the on-device app the user asked for.
- No attempt to defeat secure pairing (see Constraints).

## Anti-goals (would make this a failure even if it "works")

- Silently failing on a Light-stack device instead of clearly saying the feature
  needs the Full stack.
- A generic explorer so fiddly on 128×64 that reading one characteristic takes a
  dozen clicks — the toolkit has to be usable, not just present.
- Profiles that hard-code a single device and break on the next firmware rev of
  the same product — recognition must be by adv/UUID signature, data-driven.

## Constraints

- **Full stack only.** `gap.c` requests the central role only when
  `furi_hal_bt_is_central_supported()`. On Light, every central call returns a
  controller error. The app must detect this at entry and show a clear "needs
  Full BLE stack" screen rather than dead buttons. (hex is Full; Lupinir is still
  Light.)
- **Just Works pairing only.** `central.h` exposes no passkey / numeric-comparison
  / OOB callbacks; those methods are rejected on the central link. Targets that
  enforce secure pairing (many modern locks/keyfobs) can be scanned, enumerated
  and fingerprinted, but protected characteristics will not read/write freely.
  The app must surface this honestly per device, not present a locked
  characteristic as a failed attack.
- **Scanning vs advertising conflict.** The controller will not scan while the
  peripheral side advertises (fails with `0x92`). The app must stop advertising
  for the duration of a scan and restore it on exit (pattern documented in
  `central.h`).
- **BLE event-thread callback discipline.** Scan/notify callbacks run on the BLE
  event thread, must stay short, must not call central APIs, and must not print
  (stdout is per-thread). The app buffers in the callback and renders from the UI
  thread.
- **One outstanding GATT procedure at a time**; the central calls block on an
  internal semaphore with a timeout. UI must run these off the GUI thread (worker
  thread) so the display stays responsive.
- Authorized use: user's own hardware; no new flag needed (settled firmware
  posture).

## Approaches considered

- **A (chosen):** one unified app — generic GATT engine + pluggable, data-driven
  target profiles. The toolkit is the base; device classes are thin recognizers
  on top. One scan/connect UI, shared code, extensible. Directly realizes "all of
  the above."
- **B (rejected):** separate apps per class. Duplicates scan/connect UI three
  times, fragments recognition logic, three apps to maintain. Fights the
  cohesion the user asked for.
- **C (deferred, complementary):** CLI/APK-first scripting surface over the same
  engine. Valuable for power use and the APK companion, but a layer to add after
  A's engine is proven, not a standalone answer to on-device attacks.

## The how (decided)

- **App type & placement:** a new scene-based `gui`/`view_dispatcher` app under
  `applications/` (external `.fap`, so it ships in the `.tgz` resources and in
  both variants). **My call:** external fap, consistent with the other RF/attack
  apps and the external-CC1101 pattern, and it keeps it out of the firmware
  image's flash budget.
- **Engine layer** (`helpers/ble_central_engine`): a thin UI-thread-safe wrapper
  over `furi_ble/central.h` — owns a worker thread, serializes GATT procedures,
  buffers scan/notify events into queues the UI drains, and models one connected
  device as a `{services[] → characteristics[]}` tree with cached values.
  **Reuses `central.h` verbatim**; adds no stack code.
- **Screens (scene flow):**
  1. *Stack check* — if not Full, explain and exit.
  2. *Scan* — live list (name / addr / RSSI / recognized-profile tag), sortable,
     with a text filter. Stops peripheral advertising while scanning.
  3. *Device* — connect, MTU, then either **Explore** (generic) or a recognized
     **Profile** menu.
  4. *Explore* — service list → characteristic list (with property icons R/W/N) →
     characteristic detail: read, hex/ascii view, write (hex editor), subscribe
     and watch a notification log, and a "fuzz" action (guided incremental /
     random writes within a length, with a visible log — **my call:** opt-in,
     rate-limited, never automatic).
  5. *Capture* — save the device's adv + GATT map + read values + notification log
     to `/ext/apps_data/ble_central/<addr>-<ts>.txt` (and a machine-readable
     sidecar for the APK). 
- **Profile framework:** a profile = `{name, match(adv_report)->bool, build_menu(engine)}`.
  Recognition is data-driven (service-UUID / name / manufacturer-data
  signatures). Profiles live in `profiles/` as small C modules registered in a
  table; adding a device class is one file + one table entry.
- **Initial profiles:** universal DevInfo/Battery; keyfob/RKE (KeyDIY, Pandora
  signatures → GATT dump + key-exchange characteristic capture); lock/tracker
  (enumerate + guided probe of candidate command characteristics).
- **TDD:** the engine's pure logic — adv-data parsing (`ble_central_adv_find`
  wrapping), profile `match()` signature tests, GATT-tree model, capture-file
  formatting — is unit-tested on host (the established `test/<name>/` + gcc
  pattern). The stack-touching calls are integration-verified on hex hardware
  (scan a known device, connect, read Device Information, subscribe to a
  notifying characteristic) — real-world proof, not just a build.

## Resolved during review (my calls)

- **API surface verified:** all 22 `ble_central_*` symbols plus
  `furi_hal_bt_is_central_supported` / `stop_advertising` / `start_advertising`
  are exported (`+`) in `targets/f7/api_symbols.csv`, so the external-`.fap`
  decision needs no firmware-API change. `furi_hal_bt_is_advertising` is **not**
  exported.
- **Lifecycle ownership:** the app owns `ble_central_init` (entry) and
  `ble_central_deinit` (exit). GAP is set to the dual role
  `GAP_PERIPHERAL_ROLE | GAP_CENTRAL_ROLE` at **stack** init by `gap.c` (when
  Full), not by the app; `ble_central_init` only allocates the central module
  and registers its event handler. Therefore entering/leaving the app does **not**
  re-init GAP or drop the peripheral side.
- **Coexistence with the peripheral/APK link:** an already-established peripheral
  connection (BLE-serial companion, qFlipper) is **not** dropped by central
  activity. The only interference is that scanning stops advertising for its
  duration, so new inbound peripheral connections can't form during a scan — not
  a dropped existing link. Exit sequence: central disconnect → scan stop (which
  must restore advertising) → `ble_central_deinit` with a bounded retry, since it
  returns false until the controller confirms teardown (callbacks are detached
  regardless).
- **Restore advertising on exit:** because `is_advertising` isn't queryable from
  an external fap, the app unconditionally calls `furi_hal_bt_start_advertising`
  on teardown (Flipper's normal resting state is advertising). Documented so the
  behavior is deliberate, not a guess.

## Left to the builder

- Exact scene/view widget choices on 128×64 (submenu vs custom canvas for the
  char tree) — pick what keeps the "read a characteristic" path short.
- Capture-file format details (human + sidecar), within the goal above.
- Which specific consumer lock/tracker signatures to seed the profile table with,
  from devices the user actually has on hand (to be named during planning).
- Worker-thread/queue sizing and timeout values, guided by `central.h`'s notes.

## Scope resolution — user opted for broad, autonomous setup

The user's direction: *"just set it up for lots of different things without needing
anything from me."* So the plan drops device-specific tuning and the approval gate:

- **Generic explorer is the headline capability** — it works on any BLE peer, no
  device knowledge required. This is what "lots of different things" means in
  practice.
- **Profiles are seeded from public signatures, not the user's devices.** The v1
  profile table recognizes well-documented, publicly-known categories by their
  standard/assigned UUIDs and advertising signatures, e.g.:
  - SIG-adopted services: Device Information (0x180A), Battery (0x180F), HID
    (0x1812), Heart Rate (0x180D), Current Time, etc.
  - Nordic UART Service (common on hobby/ESP/keyfob-companion devices).
  - Apple/Tile/Google Find-My tracker advertising signatures (manufacturer-data /
    service-data patterns that are public).
  - A generic "has a writable/notify command characteristic" heuristic that flags
    likely lock/keyfob command endpoints for guided probing.
- **Keyfob key-exchange capture is best-effort/generic**, not tuned to a named
  product: where a device exposes its exchange over Just-Works-reachable GATT, the
  explorer's subscribe+log already captures it; where it enforces secure pairing,
  the app says so per the Constraints. No named-device dependency.
- **On-hardware verification** runs against whatever BLE devices are ambient (a
  phone advertising, a fitness band, the user's own gear) — scan, connect, read
  Device Information / Battery, subscribe to a notifying characteristic. Does not
  require the user to supply a specific unit.

Because the user asked for an autonomous setup, this design proceeds to planning
and implementation without a separate approval step; the committed doc is the
record of what was built and why.
