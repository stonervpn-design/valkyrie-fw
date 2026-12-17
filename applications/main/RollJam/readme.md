# RollJam + RollingPWN + RollBack (v2.1)

Rolling-code research tool for authorized testing. Drives the internal and
external CC1101 independently so capture and jamming run on separate radios.

## Attacks

- **RollJam** — jam on one radio while the other captures two consecutive
  rolling codes, then replay the first (target opens) and keep the second.
- **RollingPWN** — capture N consecutive codes from the fob
  (no jamming) and replay them back-to-back in order, rolling the receiver's
  counter window so previously-seen codes are accepted again.
- **RollBack** — the attack as its own mode (USENIX'22). Captures N consecutive
  codes (default 2), then on a dedicated replay screen: replays the sequence
  with a selectable **Order** (Forward/Reverse) and **Repeat** (1-5) to roll the
  counter back; **Re-fire** re-transmits the held last frame on demand; **Save**
  writes the whole sequence to one `/ext/subghz/RB_*.sub`; **Load** restores a
  saved sequence from SD so capture and use can be weeks apart (time-agnostic).
  Frames inside RB_*.sub are separated by a 30 ms silence sample and still play
  back as a sequence in stock Sub-GHz > Read RAW.

## Radio roles (new in v2.0)

Capture/replay run through the shared `subghz_devices_*` API, so the **Capture**
menu selects which CC1101 reads: `Internal` or `External`. The jammer always
runs on the *other* radio:

- Capture = Internal → jam on External (bit-banged CC1101, optional Flux Cap amp).
- Capture = External → jam on Internal (furi_hal_subghz noise). *Experimental:
  simultaneous internal-TX jam + external-RX capture is unverified on hardware.*

If External is selected but no module is detected, it falls back to Internal and
the jammer picks the opposite radio automatically.

## Menu

Frequency · Modulation · Attack (RollJam/RollingPWN/RollBack) · Capture
(Internal/External) · Jam Offset · PWN Codes (2–5) · Order (Fwd/Rev, RollBack)
· Repeat (1–5, RollBack) · Hardware (CC1101/Flux Cap) · START · Load RB seq

## Files

```
applications/main/RollJam/
├── application.fam
├── rolljam.c / rolljam.h / rolljam_icons.h / rolljam.png
├── scenes/
│   ├── rolljam_scene.h / rolljam_scene_config.h
│   ├── rolljam_scene_menu.c
│   ├── rolljam_scene_attack_phase1.c / _phase2.c / _phase3.c
│   ├── rolljam_scene_result.c
│   ├── rolljam_scene_rollingpwn_capture.c   (new)
│   ├── rolljam_scene_rollingpwn_replay.c    (new)
│   ├── rolljam_scene_rollback_capture.c     (new v2.1)
│   └── rolljam_scene_rollback_replay.c      (new v2.1)
├── helpers/
│   ├── rolljam_cc1101_ext.h / .c            (external bit-bang jam + internal jam)
│   ├── rolljam_radio_loader.h / .c          (new: internal/external device loader)
│   └── rolljam_receiver.h / .c              (device-API capture + replay + PWN seq)
└── views/
    └── rolljam_attack_view.h / .c
```

Saved captures: RollJam → `/ext/subghz/RJ_*.sub`; RollingPWN → `/ext/subghz/RJPWN_*_<n>.sub`; RollBack → one `/ext/subghz/RB_*.sub` (whole sequence, frame-delimited).
