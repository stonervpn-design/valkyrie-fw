# Rolling-Code "Next Code" Generator Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Add an explicit, repeatable "Next Code" action to the decoded-signal screen that transmits the captured rolling counter + 1 (then +2, +3…) for the KeeLoq family and Security+ 2.0, bypassing the used code.

**Architecture:** Ride the firmware's existing one-shot counter-override lever. Decode already publishes the captured counter into `subghz_block_generic_global`; the KeeLoq and Security+ v2 encoders already honour `subghz_block_generic_global_counter_override_set()` (emit exactly that counter, skip auto-roll). The feature sets the override to a persisted advancing counter, then runs the existing decoded-signal transmit path. No encoder changes, no new crypto, no per-protocol GenInfo mapping.

**Tech Stack:** C, Flipper f7, Valkyrie firmware (`applications/main/subghz`), `fbt` build. Host round-trip proof via gcc (`-fpermissive`) against `lib/subghz` encoders/decoders.

**Spec:** `docs/superpowers/specs/2026-12-11-next-code-generator-design.md`

## Global Constraints

- Branch: `feat/external-cc1101-all-rf-apps` in `/home/mob/vkbuild`.
- `bash fbt` (NOT `./fbt`) in this clone. Build the subghz app via the full firmware target it belongs to; success = clean compile, no new warnings in touched files.
- Edits made over `\\wsl.localhost` reintroduce CRLF — run `sed -i "s/\r$//"` on every edited `.c`/`.h` before build/commit.
- Do NOT regress existing decoded-screen actions (Send / Raw / Decrypt / Save) in either layout (legacy `widget` and Valkyrie `receiver_info_bar`).
- TX gating (`furi_hal_subghz_is_tx_allowed`) is unchanged.
- The override is **one-shot** (`cnt_need_override` self-clears on the first `_get`), and masked to `cnt_length_bit`. It must be re-set immediately before each transmit.
- Counter step is exactly **+1 per activation** (ignore `rolling_counter_mult`; by setting the override we bypass the mult path entirely).
- "Builds ≠ done": on-device transmit against the user's own remote is the final proof and is the user's step. Do not claim the feature verified from a green build.

## Review Focus

- **Counter published but zero-length (`cnt_length_bit == 0`):** the override mask becomes 0 (`generic.c:21` guards the UB), so the sent counter would collapse to 0 — the action must treat `cnt_length_bit == 0` as "no counter" and not offer itself. (Test: Task 2 gating unit.)
- **Counter wrap at the field width:** anchor near the top of the field (e.g. KeeLoq 16-bit `0xFFFF`) + step must wrap within the field, not overflow into other bits. (Test: Task 1 wrap case.)
- **Switching to a different captured signal without leaving the scene** (scrolling the receiver list): the persisted working counter must re-anchor to the new signal's published counter, not keep advancing the old one. (Test: Task 2 re-anchor unit.)
- **A capture whose key was NOT recovered** (rolling, keystore miss): decode publishes no counter → `cnt_is_available == false` → action absent, plain Send/replay still available. (Test: Task 2 gating unit.)
- **Security+ v2 counter is 28-bit** (`secplus_v2` reverses `generic.cnt` over 28 bits): the override mask/length must come from what decode published, not a hard-coded 16. (Test: Task 1 secplus_v2 case.)

---

### Task 1: Prove the next-code engine with a host round-trip

Prove, off-device, that setting the counter override and encoding yields a frame that decodes back to the same serial with counter = anchor + step, for KeeLoq and Security+ v2, including wrap. This is the real correctness gate; the GUI task only wires to it.

**Files:**
- Create/extend: the existing host round-trip harness (`subghz_valk_all`, roundtrip-base; gcc `-fpermissive`). Add a `next_code` test translation unit, e.g. `test_next_code_roundtrip.c`.
- Reads (no change): `lib/subghz/protocols/keeloq.c`, `lib/subghz/protocols/secplus_v2.c`, `lib/subghz/blocks/generic.c`.

**Interfaces:**
- Consumes: `subghz_block_generic_global_counter_override_set(uint32_t cnt)`; the global `subghz_block_generic_global.cnt_length_bit` (set it to the field width before encoding); the protocol encode/decode entry points the harness already drives for KeeLoq and Security+ v2.
- Produces: a runnable test binary/target printing `PASS`/`FAIL` per case; consumed by nothing downstream (proof only).

- [ ] **Step 1: Write the failing test — KeeLoq next-code**

```c
// Given a known KeeLoq fixture (serial S, manufacturer M in keystore, captured cnt C):
// for step in {1,2,3}:
//   subghz_block_generic_global.cnt_length_bit = 16;        // KeeLoq counter width
//   subghz_block_generic_global_counter_override_set(C + step);
//   encode -> frame; decode(frame) -> {serial2, cnt2};
//   assert(serial2 == S);
//   assert(cnt2 == (uint16_t)(C + step));
```

- [ ] **Step 2: Run it; verify it fails** (harness lacks the case / symbol).
Run: build + run the harness target. Expected: FAIL (undefined test or assertion).

- [ ] **Step 3: Implement the KeeLoq case** using the override set before each encode, decoding the produced frame and comparing serial + counter.

- [ ] **Step 4: Run; verify PASS** for steps 1,2,3. Expected: `PASS`.

- [ ] **Step 5: Add the wrap case** — anchor `C = 0xFFFF`, step 1 ⇒ expect `cnt2 == 0x0000` (16-bit wrap). Run; verify PASS.

- [ ] **Step 6: Add the Security+ v2 case** — `cnt_length_bit = 28`; anchor `C`, steps {1,2,3}; assert decoded serial matches and `cnt2 == (C + step) & 0x0FFFFFFF`. Run; verify PASS.

- [ ] **Step 7: Commit**

```bash
git add <harness files>
git commit -m "test(subghz): round-trip proof of counter-override next-code (keeloq, secplus_v2)"
```

---

### Task 2: Scene state, gating, and the custom event

Add the event and the logic that decides whether "Next Code" is offered for the current signal and what counter the next activation sends — isolated from drawing so it is independently checkable.

**Files:**
- Modify: `applications/main/subghz/helpers/subghz_custom_event.h` (add one enum value).
- Modify: `applications/main/subghz/scenes/subghz_scene_receiver_info.c` (scene-local state + helpers).

**Interfaces:**
- Consumes: `subghz_block_generic_global.{cnt_is_available, current_cnt, cnt_length_bit}` (populated by the parser update that already runs in `subghz_scene_receiver_info_update_parser`).
- Produces (for Task 3):
  - `SubGhzCustomEventSceneReceiverInfoNextCode` (new enum value, appended after `SubGhzCustomEventSceneReceiverInfoSendRaw`).
  - `static bool subghz_scene_receiver_info_next_code_available(SubGhz* subghz)` — true iff `cnt_is_available && cnt_length_bit > 0`.
  - `static uint32_t subghz_scene_receiver_info_next_code_value(SubGhz* subghz)` — returns the counter to send on this activation and advances the persisted working counter by 1; re-anchors to `current_cnt + 1` whenever the signal changed since the last call (anchor identity = `idx_menu_chosen` + published `current_cnt` at anchor time).
  - `static void subghz_scene_receiver_info_next_code_reset(void)` — clears the persisted state; called from `on_exit`.

- [ ] **Step 1: Add the enum value** `SubGhzCustomEventSceneReceiverInfoNextCode` to `subghz_custom_event.h`, appended to the `SubGhzCustomEventSceneReceiverInfo*` group.

- [ ] **Step 2: Add scene-local persisted state** in `subghz_scene_receiver_info.c`: `static bool s_next_code_active; static uint32_t s_next_code_cnt; static uint32_t s_next_code_anchor_idx; static uint32_t s_next_code_anchor_cnt;`.

- [ ] **Step 3: Implement `_next_code_available`** (gating) — exactly the Review-Focus rule: available only when a counter was published AND its length is non-zero. Fixed-code and keystore-miss captures publish nothing ⇒ false.

- [ ] **Step 4: Implement `_next_code_value`** — if not active, or the anchor (idx + published cnt) differs from the stored anchor, re-anchor: `s_next_code_cnt = current_cnt + 1`, store anchor, set active. Return `s_next_code_cnt`, then post-increment `s_next_code_cnt` by 1 for the following activation. Mask is applied by the override `_get` using `cnt_length_bit`; do not pre-mask here.

- [ ] **Step 5: Implement `_next_code_reset`** and call it from `subghz_scene_receiver_info_on_exit`.

- [ ] **Step 6: Build**
Run: `bash fbt` firmware build (subghz app). Expected: clean compile; no new warnings in `subghz_scene_receiver_info.c` / `subghz_custom_event.h`. (Re-run Task 1 harness: still PASS — no engine change.)

- [ ] **Step 7: Commit**

```bash
git add applications/main/subghz/helpers/subghz_custom_event.h applications/main/subghz/scenes/subghz_scene_receiver_info.c
git commit -m "feat(subghz): next-code scene state + gating (receiver_info)"
```

Note: scene logic has no host test framework; Steps 3–5 are verified by the firmware build plus the Task 1 engine proof. Behavioural proof is the on-device test in Task 3 (the user's step).

---

### Task 3: Wire the "Next Code" button and transmit

Render the action in both decoded-screen layouts when available, and on activation send `_next_code_value()` via the override + the existing decoded-signal transmit path.

**Files:**
- Modify: `applications/main/subghz/scenes/subghz_scene_receiver_info.c` (button in `subghz_scene_receiver_info_draw_widget` and `subghz_scene_receiver_info_draw_bar`; handler in `subghz_scene_receiver_info_on_event`; callback mapping in `subghz_scene_receiver_info_callback`).

**Interfaces:**
- Consumes: Task 2's `_next_code_available` / `_next_code_value`; `subghz_block_generic_global_counter_override_set()`; the existing Send transmit body (history-fff → txrx-fff → `SubGhzSceneTransmitter`).
- Produces: user-visible "Next Code" action; no new consumers.

- [ ] **Step 1: Legacy widget layout** — in `draw_widget`, when `info_transmittable && _next_code_available(subghz)`, add a `GuiButtonTypeLeft` (or an unused slot that does not collide with "Raw") button labelled `"Next"`, routed through `subghz_scene_receiver_info_callback`. Ensure it does not displace the existing Raw/Save/Send buttons; if the slot is taken by Raw, prefer the info-bar layout for the richer case and keep the legacy button only where a free slot exists.

- [ ] **Step 2: Callback mapping** — in `subghz_scene_receiver_info_callback`, map the chosen button/gesture for "Next" to `view_dispatcher_send_custom_event(..., SubGhzCustomEventSceneReceiverInfoNextCode)`.

- [ ] **Step 3: Valkyrie info-bar layout** — in `draw_bar`, when `info_transmittable && _next_code_available(subghz)`, `subghz_receiver_info_bar_add_button(bar, "Next", false, SubGhzCustomEventSceneReceiverInfoNextCode, 0)` adjacent to "Send"; keep "Send" as primary focus.

- [ ] **Step 4: Handle the event** — add an `else if(event.event == SubGhzCustomEventSceneReceiverInfoNextCode)` branch in `on_event` that:
  1. `if(!subghz_scene_receiver_info_update_parser(subghz)) return false;`
  2. `uint32_t next = subghz_scene_receiver_info_next_code_value(subghz);`
  3. Leave `subghz_block_generic_global.cnt_length_bit` as decode set it (do NOT overwrite — the override `_get` masks with it), then `subghz_block_generic_global_counter_override_set(next);`
  4. Run the **existing Send body verbatim** (copy `send_history` stream → `send_data` stream, rewind) then `scene_manager_next_scene(subghz->scene_manager, SubGhzSceneTransmitter);` — the encoder consumes the override and emits exactly `next`.
  5. `return true;`

- [ ] **Step 5: Build**
Run: `bash fbt` firmware build. Expected: clean compile, no new warnings in the touched file.

- [ ] **Step 6: On-device smoke (user step, recorded not claimed)** — note in the commit body that on-device verification against the user's own remote is pending; do not mark the feature "done" on build alone.

- [ ] **Step 7: Commit**

```bash
git add applications/main/subghz/scenes/subghz_scene_receiver_info.c
git commit -m "feat(subghz): Next Code action transmits captured counter + N (keeloq, secplus_v2)"
```

---

### Task 4: Document the Security+ 1.0 fast-follow

Record the deferral so it is not silently dropped.

**Files:**
- Modify: `docs/superpowers/specs/2026-12-11-next-code-generator-design.md` (append a short "Fast-follow: Security+ 1.0" note if not already precise) OR the subghz app README, builder's choice — one place, discoverable.

- [ ] **Step 1:** Add a 3–5 line note: Security+ 1.0 "next code" is out of this v1 because `subghz_txrx_gen_secplus_v1_protocol` is keyless/random and v1.0's rolling value is not exposed through the counter-override lever; it needs a key-level rolling increment, tracked as a follow-up.

- [ ] **Step 2: Commit**

```bash
git add <doc>
git commit -m "docs(subghz): note Security+ 1.0 next-code as fast-follow"
```
