# BLE Vuln Hunt Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: superpowers:executing-plans (inline). Steps use `- [ ]`.

**Goal:** Add a passive-by-default Vuln Hunt (active probe opt-in) against a selected connected BLE peer, inside the BLE Central fap.

**Architecture:** Pure host-tested analyzer (`bce_vulnscan`) over the enumerated device tree + link facts; worker-engine ops drive the reads/round-trip-writes; one scene presents and saves a ranked report.

**Tech Stack:** C, Flipper fap SDK, furi_ble/central.h, existing ble_central engine/model.

**Spec:** docs/superpowers/specs/2026-12-12-ble-vuln-hunt-design.md

## Global Constraints
- Full BLE stack only (reuse existing gate). All central I/O on the worker thread; callbacks short/non-blocking.
- Builds for BOTH `VALKYRIE_VARIANT=gates` and `=auto`. CRLF-strip UNC-written files before build. Pristine (no warnings; -Werror).
- `BceVulnFinding.text` fixed 64 B, snprintf-truncated. Findings sorted High→Info. Active probe only round-trips bytes already read (never novel payloads) and only behind a confirm.

## Review Focus
- Empty/abn tree (0 services / 0 chars) → analyzer returns 0 findings, no OOB. (Task 1 test)
- `out` smaller than findings produced → never writes past `max`. (Task 1 test)
- Characteristic read that fails mid-sweep → vuln_read_all continues, partial tree still analyzable. (Task 2, reasoned)
- Active probe on a control-point char → round-trip write of the SAME bytes, never a crafted value. (Task 4, reasoned)
- Finding text longer than 64 B → truncated, no overflow. (Task 1 test)

---

### Task 1: Pure analyzer `bce_vulnscan`
**Files:** Create `applications/system/ble_central/engine/bce_vulnscan.{h,c}`; Test `test/ble_central_vulnscan/{bce_vulnscan_test.c,run.sh}`
**Interfaces:**
- Consumes: `BceDevice`/`BceService`/`BceCharacteristic` accessors from bce_model.h.
- Produces: `BceLinkFacts`, `BceVulnSeverity`, `BceVulnFinding`, `size_t bce_vulnscan_run(const BceDevice*, BceLinkFacts, BceVulnFinding*, size_t)`.

- [ ] Step 1: Write failing tests: (a) DFU `0xFE59` service → a High finding; (b) writable 128-bit char → High "auth-free writable/command endpoint"; (c) DIS `0x2A29` readable with value → Info/Low disclosure finding containing the value; (d) empty tree → 0; (e) `max=1` with 3 findings → returns ≤ caller cap, no OOB; (f) 80-char synthetic reason → stored text strlen ≤ 63. Assert ordering High before Info.
- [ ] Step 2: Run `bash test/ble_central_vulnscan/run.sh` → FAIL (undefined).
- [ ] Step 3: Implement the signature table + severity sort in bce_vulnscan.c (pure C, no furi).
- [ ] Step 4: Run → "ALL PASS".
- [ ] Step 5: Commit.

### Task 2: Engine vuln ops
**Files:** Modify `engine/bce_engine.{h,c}`
**Interfaces:**
- Produces: events `BceEvtVulnReadDone`, `BceEvtVulnProbeDone`; `void bce_engine_vuln_read_all(BceEngine*)`; `void bce_engine_vuln_probe(BceEngine*)`; `size_t bce_engine_vuln_confirmed_count(BceEngine*)`; `bool bce_engine_vuln_confirmed(BceEngine*, size_t, uint16_t* handle)`.

- [ ] Step 1: Add `CmdVulnReadAll`/`CmdVulnProbe`, the two events, a worker-side confirmed-handle array (mutex-guarded).
- [ ] Step 2: `do_vuln_read_all`: for each service/char with props&0x02, blocking-read into the tree (reuse read path), then fire `BceEvtVulnReadDone`. `do_vuln_probe`: for each writable char (props&0x0C) with a cached value, write back the exact cached bytes; on success record handle; fire `BceEvtVulnProbeDone`.
- [ ] Step 3: Build `fap_ble_central` (gates) → compiles clean.
- [ ] Step 4: Commit.

### Task 3: Vuln scene (passive) + menu hook
**Files:** Create `scenes/ble_central_scene_vuln.c`; Modify `scenes/ble_central_scene.c`, `ble_central_app_i.h` (add `BceSceneVuln`, `BceViewTextBox` reuse), `scenes/ble_central_scene_device.c` (add "Vuln Hunt" item)
- [ ] Step 1: Add scene enum + handler-array entry; add Device-menu item routing to `BceSceneVuln`.
- [ ] Step 2: Passive flow: on enter → `vuln_read_all`; on `BceEvtVulnReadDone` → build `BceLinkFacts` (addr_type=`sel_addr_type`, has_name=`sel_profile_name!=NULL`), run `bce_vulnscan_run` into a stack/heap finding buffer, format ranked text into `text_box_store`, show text box, and save `<addr>-<ts>.vuln.txt` to `/ext/apps_data/ble_central/`.
- [ ] Step 3: Build both variants → clean; run full host suite → all ALL PASS.
- [ ] Step 4: Commit.

### Task 4: Active probe opt-in + end-to-end
**Files:** Modify `scenes/ble_central_scene_vuln.c`
- [ ] Step 1: Add a submenu action "Active probe (writes!)" → confirm widget (a button to proceed, Back cancels).
- [ ] Step 2: On confirm → `vuln_probe`; on `BceEvtVulnProbeDone` → append "CONFIRMED auth-free write: handle 0xXXXX" High findings for each confirmed handle, rewrite the report + text box.
- [ ] Step 3: Build gates AND auto → clean; full host suite ALL PASS.
- [ ] Step 4: Commit. Then: final whole-branch review, fix pass, deploy (rebuild flashable, push main, refresh Release, flash hex auto).

---
## Self-review notes
- Spec coverage: passive (T1-3), active opt-in (T4), signatures (T1), report+SD (T3), engine I/O (T2) — all mapped.
- Types consistent: `BceVulnFinding`/`BceLinkFacts` defined T1, consumed T3/T4; engine events T2 consumed T3/T4.
- Review Focus pinned: bounds/empty/truncation → T1 tests; read-fail continuation + same-bytes probe → reasoned in T2/T4 (furi, not host-testable).
