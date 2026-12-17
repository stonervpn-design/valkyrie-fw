# Design: Split RollBack into its own attack mode

Date: 2026-12-17
App: applications/main/RollJam (Valkyrie firmware)
Status: proposed

## Intent / why
The RollJam app currently exposes two attack modes: RollJam (jam + capture 2 +
replay 1st) and RollingPWN. The RollingPWN mode already performs the mechanical
"rollback" move (capture N consecutive codes, replay in order to roll the
receiver counter window) and the readme even labels it "RollingPWN / RollBack".
The owner wants RollBack to be its own, correctly-scoped attack mode that
delivers the properties of the published RollBack attack (USENIX Security 2022,
Csikor et al.) which the current RollingPWN flow does NOT: time-agnostic reuse,
re-fire on demand, and per-make replay tuning.

## Goals
- A third selectable AttackMode: RollBack, independent of RollJam and RollingPWN.
- Capture N consecutive frames from the fob (no jamming), default N=2.
- Replay the sequence with selectable ORDER (Forward/Reverse) and REPEAT (1-5),
  since different receivers need the sequence reversed and/or sent more than once.
- Re-fire on demand: after the rollback sequence rolls the counter back, keep a
  designated held unlock frame that can be re-transmitted repeatedly from the
  replay screen.
- Time-agnostic: Save the captured sequence to a single /ext/subghz/RB_*.sub, and
  Load a previously-saved sequence back from SD so capture and use can be weeks
  apart, with no re-capture.

## Non-goals
- No change whatsoever to RollJam or RollingPWN code paths or behavior.
- Not reworking RollingPWN into the Honda fixed-sequence exploit (separate task).
- No new radio/hardware work; reuse the existing internal/external CC1101 loader.

## Anti-goals (would make this a failure even if it builds)
- RollBack becoming a cosmetic relabel of RollingPWN with no new capability.
- Breaking the shipping RollingPWN or RollJam flows.

## Approaches considered
- A. New AttackMode + dedicated capture/replay scenes, reusing the existing
  pwn_seq buffer and receiver helpers; add order/repeat/re-fire/load. CHOSEN.
- B. Relabel RollingPWN as RollBack only. Rejected: owner treats them as three
  distinct attacks; adds no capability.
- C. Fold RollBack options into the RollingPWN replay scene behind the attack
  flag. Rejected: entangles two shipping-independent flows, risks regressions.

## How it gets built (decided)
- rolljam.h: add AttackMode_RollBack to the enum (after RollingPwn); add
  RollBackOrder (Forward/Reverse) and RollBackRepeat (1-5) index enums + name
  tables; add scenes RollJamSceneRollBackCapture / RollJamSceneRollBackReplay;
  add events (RollBackCaptured / RollBackReplayDone / ReFire / Load); add app
  fields rb_order_index, rb_repeat_index, rb_hold_slot.
- Menu (rolljam_scene_menu.c): RollBack selectable in Attack; add "Order" and
  "Repeat" variable items (apply to RollBack only, harmless/ignored otherwise);
  reuse "PWN Codes" (2-5) for RollBack N; START routes RollBack to RollBackCapture.
  Add a "Load RB sequence" entry that opens a file browser into RollBackReplay.
- Capture scene: mirror rollingpwn_capture (capture N consecutive into pwn_seq)
  but labeled RollBack, default N=2.
- Replay scene: buttons Replay (send sequence in rb_order, repeated rb_repeat
  times), Re-fire (re-send the held unlock frame via rolljam_transmit_signal),
  Save, and reachable Load.
- Helpers (rolljam_receiver.c/.h): add rolljam_rollback_replay(app, reverse,
  repeat); rolljam_rb_save_seq(app) -> single RB_*.sub; rolljam_rb_load_seq(app,
  path) -> restore pwn_seq + pwn_captured. Keep rolljam_pwn_* intact.

## Left to the builder
- RB_*.sub on-disk format (multi-frame layout + inter-frame gap) and the load
  parser that restores individual frames so Re-fire still has a discrete unlock.
- Which captured frame is the default "held" unlock (proposal: last captured).
- Exact menu item ordering / whether Order+Repeat are hidden for non-RollBack.
