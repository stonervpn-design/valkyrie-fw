# SDD ledger — plan: docs/superpowers/plans/2026-11-15-valkyrie-remake.md

Setup: branch `valkyrie-remake` off `main` (baseline commit 46573cb carries prior-session plugin-ship + reskin edits). Repo IS git (env header was wrong). Build host: WSL Kali (`kali-linux`, stopped; docker-desktop running). Archive dir present.

Ruling (setup): tree is git after all → use real branch + local-commit checkpoints (no push). Cost if wrong: branch cleanup.
Ruling (setup): no unit-test suite; TDD red/green maps to grep-dirty→grep-clean and build-exit-0 gates per task. Cost if wrong: a rename slips past grep — caught by Task 9 full sweep.
Ruling (setup): LF→CRLF git warnings are cosmetic (Windows checkout); ignore. Cost if wrong: none.

Pre-flight (shared interfaces):
- T1→all: rename-map is consumed by T2-T8. Verified map covers every baseline fox hit's target.
- T3→T5: valkyrie_theme symbol + Valkyrie icon paths consumed by T5 apps. OK (T3 before T5).
- T5→T7: final valkyrie_* app IDs consumed by on-device migration. OK (T5 before T7).
- T6→T7: built resources (native plugin ship) consumed by deploy. OK (T6 before T7).
- T8 standalone (APK) — no firmware interface.

---
Task 1: complete — baseline: 722 source files / 4959 lines contain "fox"; 1961 tracked paths named fox (0 in toolchain/build). Rename map written: docs/superpowers/plans/valkyrie-rename-map.md.
Ruling (exec strategy): collapse firmware Tasks 2-5 into ONE atomic scripted sweep + one build — a half-renamed tree can't build, so phased builds give no isolation; compiler errors from the full sweep ARE the isolation. Cost if wrong: one big build-fix cycle instead of several small ones.
Ruling (false-positives): protect token "Firefox"; exclude upstream vendor libs (mbedtls/stm32wb_*/libusb/mlib) from content rewrite — they hold certs, release-note "Firefox", and "Edward A. Fox" citation. Keep lib/subghz, lib/update_util, lib/flipper_application (real FoxFW edits). Cost if wrong: a stray upstream "fox" comment remains (cosmetic) — caught by Task 9 sweep.
Sweep (valkyrie_sweep.py) launched: phase1 git-mv ~1900 fox-paths, phase2 content replace. [running in background b7dvqad5r]

