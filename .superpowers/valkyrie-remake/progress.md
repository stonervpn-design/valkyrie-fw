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
Ruling (false-positives): protect token "Firefox"; exclude upstream vendor libs (mbedtls/stm32wb_*/libusb/mlib) from content rewrite — they hold certs, release-note "Firefox", and "Edward A. Fox" citation. Keep lib/subghz, lib/update_util, lib/flipper_application (real Valkyrie edits). Cost if wrong: a stray upstream "fox" comment remains (cosmetic) — caught by Task 9 sweep.
Sweep (valkyrie_sweep.py) done: phase1 moved 1961 paths, phase2 edited 714 files. Verify: 0 fox paths remain, only "Firefox" left in source. Structure OK (39 app fams, valkyrieapps group, valkyrie_theme, valkyrie_setup, commandline.scons:243 registers applications/valkyrie). Committed c33751e (clean tree). Ruling: set core.safecrlf false — autocrlf warnings (52KB) were swamping the commit pipeline. Cost if wrong: none.
Tasks 2-5: implemented via the atomic sweep. Pending build verification.
Build #1 launched (WSL Kali, ./fbt COMPACT=1 DEBUG=0) [background bsc287z6q] → log build1.log.

Task 6 diagnosis (done, read-only; patch deferred until after build #1):
- fbt_extapps.py:200-211 fal_embedded branch only Install()s the .fal to the parent work-dir; never appends a dist_entries row (unlike the else branch :219 which ships to apps_data).
- fbt_resources.py:15 iterates FW_EXTAPPS.application_map (= appenv["EXT_APPS"]) and copies each app's own .compact to its dist_path. BuildAppElf (fbt_extapps:284) registers EVERY built app incl. embedded plugins into EXT_APPS[appid]; the plugin's Install at :206 runs inside the PLUGIN's own build(), so the plugin IS in the map.
- Therefore the fix = append (parent.is_default_deployable, f"apps_assets/{parent_app_id}/plugins/{compact.name}") to the plugin's dist_entries in the fal_embedded branch. Prior "didn't work" was the stale-resources measurement error noted earlier, not a code reason. Verify Task 6 with real `fbt resources` + apps_assets count (expect >=52).
- Note: `./fbt` default does NOT run resources dist, so build #1 validates compile only; Task 6 needs its own `fbt resources`.

Build #1 early phase surfaced leftover EMPTY fox husk dirs (git mv leaves empty source dirs; git doesn't track dirs). Confirmed 0 files in them (all content moved to valkyrie paths, verified present). Removed: applications/fox, applications/settings/valkyrie_setup, assets/fox, assets/icons/Fox. No content lost. fbt's "missing manifest" warnings were harmless skip-notices. 0 fox-named dirs remain. (Not yet committed — will fold into next checkpoint.)

Build #1 result: COMPILED OK but hit Flipper SDK-API gate — renamed exported fns changed api_symbols.csv; fbt staged 22 new syms `?`, refused finalize. Fix: `?`→`+` (22) + Version 89.0→90.0. Rebuild=build #2 [bg b1jjgz394].

Task 8 (APK) done in parallel (separate repo, no git — backed up 1591 files to scratchpad/apk_src_backup). apk_sweep.py: moved 229 fox-paths (com/valkyrie→com/valkyrie, cpp/valkyriegpu→cpp/valkyriegpu, test tree), edited 230 files. namespace+applicationId=com.valkyrie.companion; JNI Java_com_valkyrie_*→com_valkyrie; loadLibrary("valkyriegpu")→"valkyriegpu". 0 fox refs/paths left (excl build/.cxx). Husks force-removed. Ruling: parallelized Task 8 (Win/gradle) with firmware build #2 (WSL) — independent, no conflict.

Task 8 APK build: BUILD SUCCESSFUL 1m52s. app-debug.apk 51MB. Native rename verified: libvalkyriegpu.so built (not libvalkyriegpu), libchamcrypto.so intact, JNI under com_valkyrie, 0 errors. Compile verified. Install/uninstall-old deferred to deploy phase (user pre-approved full package rename in plan Q&A). Awaiting firmware build #2.

Build #2 (post-API-finalize): CLEAN SUCCESS, exit 0, no FBT errors / no undefined refs. firmware.dfu 881KB; dist artifact already named flipper-z-f7-full-valkyrie-v2.1.dfu. => Tasks 2-5 BUILD-VERIFIED (full de-fox rename compiles+links).
Task 6: applied fbt_extapps.py fal_embedded fix (append apps_assets dist-entry). Archived fbt_extapps.py + api_symbols.csv. Committed c763981. Running `fbt resources` [bg ba5ynfs21] to verify apps_assets populates (expect 52: nfc 16 incl nfc_felica, mfkey 1, proto_pirate 35).
`fbt resources` (ba5ynfs21) FAILED at FAP compile: valkyrie_portal format-truncation (-Werror). ROOT: rename grew brand literals inside snprintf into tight fixed buffers ("WIFIFOXPORTAL:"→"WIFIVALKYRIEPORTAL:" +5; "/ext/apps_data/valkyrie_esp32/"→"valkyrie_esp32/" +5). This is a genuine rename side-effect class. So apps_assets stayed STALE (17:22) — Task 6 still UNVERIFIED (build died before dist). build #2 passed because it didn't build valkyrie_portal.fap (firmware target != faps target; no .fap produced).
Fixes: valkyrieportal_menu.c cmd[+32]→[+64] (2 spots); ValkyrieHub/wifi_menu.c + file_downloader/wifi_menu.c wardrive path[72]→[96]. Other tight buffers (http/scripts/ai_chat/deauth) use non-fox protocol prefixes — unaffected. flasher cmsg[112] fits. (FAP-source edits — no archive needed.)
Build #3 `./fbt faps -k` [bg buik1z0ee] = keep-going to surface ALL remaining fap compile errors at once. Then final `./fbt resources` to verify Task 6 + produce shippable tree.

Build #3 (faps -k) complete list: format-truncation FIXED (valkyrie_portal/wardrive gone). Remaining 24 errors ALL = `I_valkyrie_64x64 undeclared` across nfc/nfc_magic/picopass/desktop_settings/mfkey/spi_mem. ROOT: STALE .extapps cache — build/.extapps had pre-rename dirs (valkyrie_nfc_io, valkyriehub) + icon headers still with valkyrie_64x64 symbols; incremental build didn't regen per-FAP icon headers after PNG rename (fap_icon_assets). PNGs DO exist renamed. Same stale-cache family as apps_assets@17:22.
Fix: rm -rf build/.extapps + build/resources (keep valkyrie-correct firmware core from build #2), rebuild. Build #4 `./fbt resources` [bg b17p0oogf] regenerates all faps fresh (→ I_valkyrie_64x64) + resource tree (→ verifies Task 6 apps_assets). 

Build #4 (clean fap+resources): CLEAN, 0 errors. Task 6 VERIFIED: apps_assets = 52 FRESH plugins (01:41 today) nfc 16 (incl nfc_felica) + mfkey 1 + proto_pirate 35. Icon errors cleared (I_valkyrie_64x64 generates). Committed fap buffer fixes 84ff424.
Task 9 parity sweep: firmware 0 non-Firefox fox hits, 0 fox app IDs; APK 0 fox source/paths. BOTH TREES FOX-CLEAN.
Build #5 `./fbt updater_package` [bg bw533k17x] = produce flashable bundle.
STATUS: build+verify phase COMPLETE (T1-6, T8-build, T9-sweep). Remaining = DEPLOY (T7 flash/migrate, T8 install, T9 on-device smoke) — holding for user (outward + freeze history).

Build #5 updater_package: hit the copro/radio SAFETY GUARD (radio.bin bundling needs --I-understand-what-I-am-doing=yes = brick risk). Components all built fine. Regenerated RADIO-LESS package via update.py generate (--stage = dist pkg updater.bin): dist/f7-C/valkyrie-update/ = update.fuf(350B) + firmware.dfu(881KB) + resources.ths(15.06MB, plugins confirmed) + updater.bin. No radio = no brick risk. READY TO FLASH.
Note: firmware core built incrementally-clean (build #2 compiled all renamed src); faps/resources wiped+rebuilt clean (build #4). Full-from-scratch ./fbt not run (optional; ~45min; evidence says unnecessary).
DEPLOY READY. Awaiting user: device connected? method (qFlipper/SD-reader recommended over 15MB serial that froze last time). APK app-debug.apk ready to adb install.

DEPLOY NOTE (Task 7/8-install): on-device flash is outward + last full-flash FROZE device (15MB serial). Prior "flash" instructions were prior-context, not current consent. Plan: finish build-side (T6 verify, T9 grep sweep, package update.py), THEN coordinate the actual flash/migration/APK-install with user before touching hardware.


