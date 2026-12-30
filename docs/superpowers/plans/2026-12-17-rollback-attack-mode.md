# RollBack Attack Mode Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Add a third, independent `RollBack` attack mode to the RollJam app (capture N consecutive frames, replay with order/repeat control, re-fire a held unlock on demand, save/load the sequence to SD) without touching the shipping RollJam or RollingPWN flows.

**Architecture:** Additive only. Reuse the existing `pwn_seq` buffer, capture ISR, and `rolljam_tx_setup`/`rolljam_tx_one` TX primitives. Add one new AttackMode, two new scenes, two menu items (Order, Repeat), a Load row, and four receiver helpers. RollingPWN keeps its own scenes/helpers unchanged.

**Tech Stack:** Flipper Zero C (furi, gui scene_manager, subghz devices API, storage, dialogs). Build target `fap_rolljam`.

**Spec:** docs/superpowers/specs/2026-12-17-rollback-attack-mode-design.md

## Verification model (read first)
This app has **no host unit-test harness**; on-device scenes cannot be pytest-ed. The automatic gate per task is a clean FAP compile:

```
cd ~/vkbuild && ./fbt fap_rolljam
```

Expected: exit 0, no errors. The real proof is the **on-device check** listed in each task; per project rule, nothing is "done" until the owner confirms it on hardware. Install by copying `build/f7-firmware-C/.extapps/rolljam.fap` to the Flipper microSD (`/ext/apps/Sub-GHz/`), not by reflashing firmware.

## Global Constraints
- Do NOT modify RollJam (phase1/2/3/result) or RollingPWN (rollingpwn_capture/replay, `rolljam_pwn_*`) code paths. RollBack is purely additive.
- New scenes appended at the END of the `RollJamScene` enum and at the END of all three handler arrays in `rolljam.c`, so existing scene indices never shift.
- We build only the FAP (`fap_rolljam`); no firmware reflash, so the BLE FULL-stack firmware rule does not apply to this work.
- RawSignal cap is `RAW_SIGNAL_MAX_SIZE` (4096); sequence cap is `ROLLJAM_PWN_MAX` (5). All load/parse paths MUST clamp to these.
- Sequence delimiter constant: `#define RB_GAP_SENTINEL 30000` — one int16 sample of 30000 us written between frames in the combined .sub. Stock Flipper plays it as a 30 ms inter-frame gap; our loader splits frames on it. No non-standard file lines.

## Review Focus
- Load of a foreign/malformed .sub (no sentinel, not an RB file): must load as a single clamped frame or reject — never crash. (Task 6)
- A frame whose sample run exceeds 4096 on load: clamp to `RAW_SIGNAL_MAX_SIZE`, no buffer overflow. (Task 6)
- A file containing more than 5 frames: stop at `ROLLJAM_PWN_MAX`, no overflow. (Task 6)
- Reverse-order replay with an invalid/empty slot in the middle: skip invalid slots, TX nothing garbage. (Task 4)
- Re-fire when `rb_hold_slot` references an empty/invalid frame (capture aborted): guard, no-op with a logged message. (Task 4)

---

### Task 1: Types, name tables, constants, app state

**Files:**
- Modify: `applications/main/RollJam/rolljam.h`
- Modify: `applications/main/RollJam/rolljam.c`

**Interfaces — Produces:**
- `AttackMode_RollBack` (enum value, inserted before `AttackMode_COUNT`).
- `typedef enum { RBOrder_Forward=0, RBOrder_Reverse, RBOrder_COUNT } RollBackOrderIndex;` + `extern const char* rb_order_names[];`
- `typedef enum { RBRepeat_1=0, RBRepeat_2, RBRepeat_3, RBRepeat_4, RBRepeat_5, RBRepeat_COUNT } RollBackRepeatIndex;` + `extern const uint8_t rb_repeat_values[];` + `extern const char* rb_repeat_names[];`
- `#define RB_GAP_SENTINEL 30000`
- Scene enum values `RollJamSceneRollBackCapture`, `RollJamSceneRollBackReplay` (appended before `RollJamSceneCount`).
- Events `RollJamEventRollBackCaptured`, `RollJamEventRollBackReplayDone`, `RollJamEventReFire`, `RollJamEventLoad` (appended to `RollJamEvent`).
- App fields: `RollBackOrderIndex rb_order_index; RollBackRepeatIndex rb_repeat_index; uint8_t rb_hold_slot;`

- [ ] **Step 1: Edit `rolljam.h`** — add the enum values, order/repeat enums, `RB_GAP_SENTINEL`, two scene enum values, four events, and three app fields listed in Produces. Keep `AttackMode_RollBack` as the last value before `_COUNT`.
- [ ] **Step 2: Edit `rolljam.c`** — append `"RollBack"` to `attack_mode_names[]`; add `rb_order_names[] = {"Forward","Reverse"}`, `rb_repeat_values[] = {1,2,3,4,5}`, `rb_repeat_names[] = {"1","2","3","4","5"}`. Do NOT touch the handler arrays yet.
- [ ] **Step 3: Edit `rolljam_app_alloc()` in `rolljam.c`** — initialise `app->rb_order_index = RBOrder_Forward; app->rb_repeat_index = RBRepeat_2; app->rb_hold_slot = 0;`
- [ ] **Step 4: Build gate** — `./fbt fap_rolljam`. Expected: exit 0 (new enums/tables unused but valid; handler arrays still match the pre-existing runtime scenes because the two new scene values are not yet reached).
- [ ] **Step 5: Commit** — `git add -A && git commit -m "feat(rolljam): rollback types, name tables, app state"`

### Task 2: RollBack scene stubs + menu wiring (selectable, enters placeholder)

**Files:**
- Create: `applications/main/RollJam/scenes/rolljam_scene_rollback_capture.c`
- Create: `applications/main/RollJam/scenes/rolljam_scene_rollback_replay.c`
- Modify: `applications/main/RollJam/scenes/rolljam_scene.h`
- Modify: `applications/main/RollJam/rolljam.c` (handler arrays)
- Modify: `applications/main/RollJam/scenes/rolljam_scene_menu.c`

**Interfaces — Consumes:** Task 1 enums/events/fields.
**Produces:** `rolljam_scene_rollback_capture_on_{enter,event,exit}`, `rolljam_scene_rollback_replay_on_{enter,event,exit}` (standard scene signatures). Static `s_pwn_item` handle in menu for the per-mode default.

- [ ] **Step 1:** Declare the six new scene functions in `rolljam_scene.h` (enter/event/exit for both scenes).
- [ ] **Step 2:** Create both stub .c files: `on_enter` shows a `widget` placeholder titled "RollBack" with text "stub"; `on_event` returns false except `SceneManagerEventTypeBack` which returns to the menu; `on_exit` resets the widget.
- [ ] **Step 3:** Append the six handlers to the three arrays in `rolljam.c` in the SAME order as the scene enum (capture then replay), matching the appended enum positions.
- [ ] **Step 4:** In `rolljam_scene_menu.c` `rolljam_scene_menu_on_event`, route `AttackMode_RollBack` on START to `scene_manager_next_scene(..., RollJamSceneRollBackCapture)` (reset `pwn_seq`/`pwn_captured`/`pwn_target` exactly as the RollingPwn branch does). RollJam and RollingPwn branches unchanged.
- [ ] **Step 5:** In `rolljam_scene_menu.c` add a static `s_pwn_item`; store the PWN item there where it is created; in `menu_attack_changed`, when the new mode is `AttackMode_RollBack` set `app->pwn_count_index = PwnCountIndex_2`, `app->pwn_target = pwn_count_values[PwnCountIndex_2]`, and update `s_pwn_item` text (per-mode default N=2; minor UX call).
- [ ] **Step 6: Build gate** — `./fbt fap_rolljam`. Expected exit 0.
- [ ] **Step 7: On-device check** — Attack cycles RollJam / RollingPWN / RollBack; selecting RollBack sets PWN Codes to 2; START enters the RollBack stub; Back returns to the menu.
- [ ] **Step 8: Commit** — `git commit -am "feat(rolljam): rollback mode selectable with stub scenes"`

### Task 3: RollBack capture scene

**Files:**
- Modify: `applications/main/RollJam/scenes/rolljam_scene_rollback_capture.c`

**Interfaces — Consumes:** `rolljam_radio_open`/`rolljam_radio_close`, `rolljam_pwn_capture_start(app, slot)`, `rolljam_capture_stop`, `rolljam_signal_is_valid`, `rolljam_signal_cleanup`, `rolljam_capture_sample_rssi`/`rolljam_capture_get_rssi` (all existing). **Produces:** on completion sets `app->rb_hold_slot = app->pwn_captured - 1` and advances to `RollJamSceneRollBackReplay`.

- [ ] **Step 1:** Implement capture by mirroring `rolljam_scene_rollingpwn_capture.c` logic (periodic RSSI timer, per-slot validity, false-capture retry, advance through `pwn_target` slots) but with header label "RollBack" and emitting `RollJamEventRollBackCaptured`.
- [ ] **Step 2:** On the final valid capture, set `app->rb_hold_slot = app->pwn_captured - 1` before `scene_manager_next_scene(..., RollJamSceneRollBackReplay)`.
- [ ] **Step 3:** Back/cancel path: stop capture, close radio, return to the menu (same as rollingpwn capture).
- [ ] **Step 4: Build gate** — `./fbt fap_rolljam`. Expected exit 0.
- [ ] **Step 5: On-device check** — RollBack START captures N=2 consecutive fob presses (counter shows 1/2, 2/2) then advances to the replay screen.
- [ ] **Step 6: Commit** — `git commit -am "feat(rolljam): rollback capture scene"`

### Task 4: RollBack replay + re-fire

**Files:**
- Modify: `applications/main/RollJam/scenes/rolljam_scene_rollback_replay.c`
- Modify: `applications/main/RollJam/helpers/rolljam_receiver.h`
- Modify: `applications/main/RollJam/helpers/rolljam_receiver.c`

**Interfaces — Consumes:** `rolljam_tx_setup`, `rolljam_tx_one` (static in receiver.c), `rolljam_transmit_signal`, `rolljam_radio_close`, app fields `rb_order_index`/`rb_repeat_index`/`rb_hold_slot`. **Produces:**
- `void rolljam_rollback_replay(RollJamApp* app, bool reverse, uint8_t repeat);`

- [ ] **Step 1:** Implement `rolljam_rollback_replay` in receiver.c: `rolljam_tx_setup(app)` once; loop `repeat` times; each pass iterate slots `0..pwn_captured-1` forward, or `pwn_captured-1..0` when `reverse`; skip any slot where `!valid || size==0` (Review Focus: mid-sequence invalid slot); `rolljam_tx_one` each with a 40 ms inter-frame delay; `subghz_devices_idle` at the end. Declare in receiver.h.
- [ ] **Step 2:** Implement the replay scene UI with four actions — Replay, Re-fire, Save, Load. Use the DialogEx/Popup pattern from `rolljam_scene_rollingpwn_replay.c`. Replay calls `rolljam_rollback_replay(app, app->rb_order_index == RBOrder_Reverse, rb_repeat_values[app->rb_repeat_index])`. Header shows captured count, order, and repeat.
- [ ] **Step 3:** Re-fire (`RollJamEventReFire`): guard `rb_hold_slot < pwn_captured && pwn_seq[rb_hold_slot].valid` (Review Focus: empty hold slot) then `rolljam_transmit_signal(app, &app->pwn_seq[app->rb_hold_slot])`; else show a "no held code" popup and log.
- [ ] **Step 4:** Save action sends `RollJamEventSaveSignal` (handler added in Task 5). Load action sends `RollJamEventLoad` (handler added in Task 6). Wire both buttons now; they may no-op until then.
- [ ] **Step 5: Build gate** — `./fbt fap_rolljam`. Expected exit 0.
- [ ] **Step 6: On-device check** — Replay transmits the sequence; toggling Order/Repeat in the menu changes direction/count (observe on an SDR or the target); Re-fire re-sends the last frame repeatably.
- [ ] **Step 7: Commit** — `git commit -am "feat(rolljam): rollback replay, order/repeat, re-fire"`

### Task 5: Save sequence to a single RB_*.sub

**Files:**
- Modify: `applications/main/RollJam/helpers/rolljam_receiver.h`
- Modify: `applications/main/RollJam/helpers/rolljam_receiver.c`
- Modify: `applications/main/RollJam/scenes/rolljam_scene_rollback_replay.c`

**Interfaces — Consumes:** the static `rolljam_write_sub` header/preset logic (factor its header-writing so both single- and multi-frame writers share it, or inline a sibling writer). **Produces:**
- `void rolljam_rb_save_seq(RollJamApp* app);` — writes `/ext/subghz/RB_<timestamp>.sub`.

- [ ] **Step 1:** Implement `rolljam_rb_save_seq`: open one file, write the same header block as `rolljam_write_sub` (Filetype / Version / Frequency / Preset-from-mod_index / Protocol RAW). Then for each valid slot `i` in `0..pwn_captured-1`, emit its samples as `RAW_Data:` chunks (<=512 per line, reuse the existing chunk loop); between consecutive frames write one extra sample equal to `RB_GAP_SENTINEL`. Close. Declare in receiver.h.
- [ ] **Step 2:** In the replay scene, handle `RollJamEventSaveSignal` -> `rolljam_rb_save_seq(app)` + a "Saved to /ext/subghz/RB_*" popup (mirror the rollingpwn Save popup).
- [ ] **Step 3: Build gate** — `./fbt fap_rolljam`. Expected exit 0.
- [ ] **Step 4: On-device check** — Save writes one RB_*.sub; opening it in stock Sub-GHz > Read RAW plays the frames back-to-back with ~30 ms gaps.
- [ ] **Step 5: Commit** — `git commit -am "feat(rolljam): save rollback sequence to single .sub"`

### Task 6: Load sequence from RB_*.sub (parser + file browser)

**Files:**
- Modify: `applications/main/RollJam/helpers/rolljam_receiver.h`
- Modify: `applications/main/RollJam/helpers/rolljam_receiver.c`
- Modify: `applications/main/RollJam/scenes/rolljam_scene_menu.c`
- Modify: `applications/main/RollJam/scenes/rolljam_scene_rollback_replay.c`

**Interfaces — Produces:**
- `bool rolljam_rb_load_seq(RollJamApp* app, const char* path);` — parses the header (sets `frequency`, maps Preset back to `mod_index`), reads all `RAW_Data` integers, splits on `RB_GAP_SENTINEL` into frames -> `pwn_seq[0..]`, sets `pwn_captured` and `rb_hold_slot = pwn_captured - 1`. Returns false on open/parse failure.

- [ ] **Step 1:** Implement `rolljam_rb_load_seq`: stream the file line by line (`storage_file_open` FSAM_READ + a line reader). Parse `Frequency:` and `Preset:` into app fields; accumulate integers from every `RAW_Data:` line into the current frame; on a sample equal to `RB_GAP_SENTINEL`, finalise the current frame and start the next. CLAMP each frame to `RAW_SIGNAL_MAX_SIZE` and stop after `ROLLJAM_PWN_MAX` frames (Review Focus: oversize frame, too many frames). A file with no sentinel yields one frame (Review Focus: foreign .sub). Mark a frame `valid=true` only when `size>=20`; set `pwn_captured` to the valid-frame count. Return false if zero valid frames.
- [ ] **Step 2:** Menu Load entry — add a "Load RB" row (after START). On the enter-callback for its index send `RollJamEventLoad`; in `menu_on_event`, open `furi_record_open(RECORD_DIALOGS)`, `dialog_file_browser_show` rooted at `/ext/subghz` with a `.sub` filter; on pick call `rolljam_rb_load_seq`; on success `scene_manager_next_scene(..., RollJamSceneRollBackReplay)`; close the dialogs record.
- [ ] **Step 3:** Also handle `RollJamEventLoad` from the replay scene Load button via the same browse+load path (factor into a helper used by both, or duplicate minimally).
- [ ] **Step 4: Build gate** — `./fbt fap_rolljam`. Expected exit 0.
- [ ] **Step 5: On-device check** — Save a sequence, restart the app, Load RB, pick the file, land on the replay screen, Replay reproduces the sequence; loading a non-RB .sub does not crash.
- [ ] **Step 6: Update `readme.md` + `application.fam`** — document RollBack as a third mode; bump `fap_version` to "2.1"; note RB_*.sub save/load.
- [ ] **Step 7: Commit** — `git commit -am "feat(rolljam): load rollback sequence from .sub + docs"`
