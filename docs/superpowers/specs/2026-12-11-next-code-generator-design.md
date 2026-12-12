# Rolling-Code "Next Code" Generator — Design

**Status:** Approved (2026-12-11)
**Branch:** `feat/external-cc1101-all-rf-apps`
**Owner:** Stone

## Intent / Why

From a single captured frame of a supported rolling-code remote, let the user
transmit the **next** valid code the receiver will accept — the one *after* the
captured frame — so the captured (already-used) code is bypassed and the remote
is ready to actuate the target. Each subsequent activation advances one more
step (N+1, then N+2, N+3…), so the feature is a repeatable "send the next one"
rather than a one-shot.

This is for the user's own remotes/vehicles in an authorized context.

## Goals

- On the decoded-signal screen, an explicit, clearly-labelled action that
  transmits **captured counter + 1** for the supported protocols.
- **Repeatable:** a subsequent activation sends the *next* counter
  (captured+2, +3, …), not the same N+1 again.
- No new cryptography and no per-protocol encoder edits: reuse the firmware's
  existing, proven encoders and counter machinery.
- Graceful, honest degradation: when the captured signal carries no usable
  counter (fixed-code, or rolling whose key was not recovered), the action is
  not offered; plain Send / replay remains available.

## Non-goals

- Key cracking or key recovery. The feature works only when decode already
  recovered the counter (i.e. the manufacturer key was in the keystore).
- Counter *resync* beyond stepping forward (no "jump 256 ahead" sweeps; that is
  what held/endless TX already does).
- Fixed-code protocols (no "next" exists).

## Anti-goals (would make this a failure even if it "works")

- Transmitting the **captured** code instead of the next one (no bypass → the
  receiver may reject it as already-seen, or it actuates with the stale code).
- Silently sending the same N+1 on every press (defeats "ready for the next
  activation").
- Claiming a protocol is supported without a decode→generate→decode round-trip
  proving serial matches and counter = N+step.

## Constraints

- Flipper f7, Valkyrie firmware; this lives in `applications/main/subghz`.
- Must not regress the existing Send / Raw / Decrypt / Save actions on the
  decoded-signal screen (`subghz_scene_receiver_info.c`).
- UK region: TX gating stays as-is (`furi_hal_subghz_is_tx_allowed`).

## Approaches considered

**Approach A — per-protocol GenInfo mapping (original sketch).** On the decoded
screen, read protocol+serial+btn+counter+manufacturer, fill the matching
`GenInfo`/`GenType`, and call the matching `subghz_txrx_gen_<proto>_protocol()`
with cnt+1. Works, but: (1) it is per-protocol glue for ~9 protocols, each a
place to get the key/learning-scheme mapping subtly wrong; (2) grounding showed
it largely duplicates behaviour that **already exists** — the KeeLoq and
Security+ v2 encoders already advance the counter on transmit.

**Approach B — the global counter-override lever (CHOSEN).**
The lever is real: both the KeeLoq external encoder
(`applications/main/subghz/protocols_ext/enc_keeloq.c`, via
`lib/subghz/protocols/keeloq.c`) and the in-tree Security+ v2 encoder
(`lib/subghz/protocols/secplus_v2.c:214-236`) consult a one-shot override
before auto-rolling the counter:
`subghz_block_generic_global_counter_override_set(cnt)` / `..._get(&cnt)`
(`generic.c:9-28`). On the **normal (non-raw) transmit** the KeeLoq plugin runs
with `counter_up == true` (`enc_keeloq.c:546`) and, seeing `cnt_need_override`,
forces `bypass` and consumes the override (`enc_keeloq.c:230, 513-515`); so the
encoder emits **exactly** that counter (masked to `cnt_length_bit`) and skips
its own increment. The flag self-clears after one encode.

**Correction found during implementation (recorded for honesty):** the initial
sketch of this approach assumed decode *already* publishes the captured counter
to `subghz_block_generic_global`. That is FALSE for the KeeLoq family and
Security+ v2 — their captured counter is **encrypted inside the fff `Key` hop**
and is only recovered inside the decoder; only a few protocols (renault_v1 etc.)
publish. So this approach requires a **small display-path publish in each target
decoder** (the renault_v1 pattern): KeeLoq `get_string` and Security+ v2
`deserialize` call `subghz_block_generic_global_publish_cnt(cnt, width)` when the
counter is recovered. This is two shared-fw decoder edits (publish only; no
decode/encode behaviour change), archived per the core-firmware-change rule. The
approach is therefore **per-protocol** (publish width + a per-family step rule),
not the fully protocol-agnostic lever first imagined.

A new scene action:
1. Resets the published-counter flag per signal, then reads the freshly
   published `current_cnt` as the anchor and advances a persisted working step.
2. Computes the exact next counter with one shared, host-tested pure function
   `subghz_next_code_step(anchor, step, width)` (`helpers/subghz_next_code.h`):
   KeeLoq (width 16) = modular wrap; Security+ v2 (width 28) = the windowed
   counter `[0x0E500000, 0x0FFFFFFE]` wrapping to the floor (mirrors
   `secplus_v2.c:228-236`).
3. Sets `subghz_block_generic_global_counter_override_set(next)` and runs the
   **existing** decoded-signal transmit (history-fff → txrx-fff →
   `SubGhzSceneTransmitter`). The encoder consumes the override.
4. Each further activation advances one more step (N+1, N+2 …).

**Chosen: Approach B.** No new crypto and no encoder changes; reuses the proven
encoders via the override they already honour. Two tiny decoder-publish edits
are the cost. Graceful "no key" fallback is automatic: when nothing is published
(fixed-code, or keystore miss), the action is not offered and plain Send/replay
remains.

## Scope (v1) and the Security+ deferral

**In v1 (shipped):** the KeeLoq family — standard KeeLoq, BFT, Alutech AT-4N,
Jarolift, Came Atomo, Nice FloR-S, FAAC SLH, and the keystore-keyed KeeLoq
manufacturers. Its counter is recovered in the decoder's `get_string`
(published there), the external encoder honours the override on the normal TX,
and the counter semantics are a clean 16-bit modular wrap.

**Deferred to fast-follow (documented, not silently dropped):**

- **Security+ 2.0** — originally in v1, deferred during implementation. Two
  blockers found in review: (1) its decoder uses the shared
  `subghz_protocol_decoder_common_get_string` (no publish hook) and its
  `generic.cnt` is not visibly reconstructed on `deserialize` of a loaded
  signal, so the captured counter cannot be confirmed available for a
  history/replayed signal without deeper work; (2) its counter is the windowed
  value `[0x0E500000, 0x0FFFFFFE]` wrapping to the floor. Shipping it unverified
  would risk transmitting a wrong/desyncing code (an anti-goal). The pure step
  function already implements the window and is host-tested, ready for this
  follow-up once the decode-side counter recovery is confirmed.
- **Security+ 1.0** — its generator (`subghz_txrx_gen_secplus_v1_protocol`)
  takes no serial/counter and invents a random serial; v1.0's rolling value is
  not exposed through the override lever. Needs its own mechanism.

## UX

On the decoded-signal screen (`subghz_scene_receiver_info`), when a counter was
published for the current signal, add a **"Next"** action alongside Send/Raw/Save
in the Valkyrie `receiver_info_bar` (info-bar only by design: the legacy widget
layout has no free `GuiButton` slot in the transmittable+raw case and its shared
callback cannot disambiguate a fourth action; legacy users keep Send). It
transmits anchor+1 in-scene; activating again transmits anchor+2, and so on.
When no counter was
published, the action is absent and the screen behaves exactly as today.

## What's left to the builder

- Exact button placement/label styling within the existing widget and
  `receiver_info_bar` layouts, matching current conventions.
- Where to persist the working counter + anchor identity across presses
  (scene-local static vs. a `SubGhz` field) — builder's call, kept local and
  reset on scene exit / when the anchor signal changes.
- The per-protocol round-trip verification harness location (reuse the existing
  `subghz_valk_all` / round-trip base where practical).
