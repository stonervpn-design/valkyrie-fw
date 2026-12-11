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

**Approach B — ride the existing global counter-override lever (CHOSEN).**
Grounding established two facts in the live tree:
- Decode **publishes** the captured counter and its bit-length into a global:
  `subghz_block_generic_global_publish_cnt(cnt, length_bit)` →
  `subghz_block_generic_global.{current_cnt, cnt_length_bit, cnt_is_available}`
  (`lib/subghz/blocks/generic.c`). It is published only when a counter was
  actually recovered — i.e. only for a keyed rolling decode.
- Both the KeeLoq encoder (`lib/subghz/protocols/keeloq.c:242-320`) and the
  Security+ v2 encoder (`lib/subghz/protocols/secplus_v2.c:214-236`) consult a
  one-shot override before auto-rolling:
  `subghz_block_generic_global_counter_override_set(cnt)` /
  `..._get(&cnt)` (`generic.c:9-28`). When set, the encoder emits **exactly**
  that counter (masked to `cnt_length_bit`) and skips its auto-increment; the
  flag self-clears after one encode.

So "next code" needs no GenInfo mapping and no encoder changes. A new action:
1. On first use for a given captured signal, reads the published
   `current_cnt` as the anchor and sets the working counter to anchor+1.
2. Calls `subghz_block_generic_global_counter_override_set(working_cnt)` with
   the published `cnt_length_bit`.
3. Runs the **existing** transmit of the decoded signal (the same history-fff →
   txrx-fff → `SubGhzSceneTransmitter` path the current "Send" uses).
4. On the next activation, advances working_cnt by 1 and repeats from step 2.

This is protocol-agnostic: it works for every protocol that (a) publishes a
counter on decode and (b) honours the override — which today is the whole
KeeLoq family and Security+ v2. Encoders are untouched; the only new code is the
action + the small persisted-counter state + the gating that hides the action
when no counter was published.

**Chosen: Approach B.** Less code, no new crypto, reuses proven encoders, and
auto-covers "no key" (nothing published → action hidden) without special cases.

## Scope (v1) and the Security+ split

**In v1:** every protocol whose decode publishes a counter and whose encoder
honours the override. Verified targets to round-trip before shipping:

- KeeLoq family: standard KeeLoq, BFT, Alutech AT-4N, Jarolift, Came Atomo,
  Nice FloR-S, FAAC SLH, and the keystore-keyed KeeLoq manufacturers.
- **Security+ 2.0** — counter-parameterised encoder; fits cleanly.

**Deferred to fast-follow (documented, not silently dropped):**

- **Security+ 1.0.** Its generator (`subghz_txrx_gen_secplus_v1_protocol`) takes
  no serial/counter and invents a random serial; v1.0's rolling value is not
  exposed through the override lever the same way. A real "next code" for v1.0
  needs its own mechanism (incrementing the rolling value embedded in the
  captured key) and is out of this v1.

## UX

On the decoded-signal screen (`subghz_scene_receiver_info`), when a counter was
published for the current signal, add a **"Next Code"** action alongside
Send/Raw/Save (both the legacy widget button layout and the Valkyrie
`receiver_info_bar`). Activating it transmits anchor+1 and shows the counter
value sent; activating again transmits anchor+2, and so on. When no counter was
published, the action is absent and the screen behaves exactly as today.

## What's left to the builder

- Exact button placement/label styling within the existing widget and
  `receiver_info_bar` layouts, matching current conventions.
- Where to persist the working counter + anchor identity across presses
  (scene-local static vs. a `SubGhz` field) — builder's call, kept local and
  reset on scene exit / when the anchor signal changes.
- The per-protocol round-trip verification harness location (reuse the existing
  `subghz_valk_all` / round-trip base where practical).
