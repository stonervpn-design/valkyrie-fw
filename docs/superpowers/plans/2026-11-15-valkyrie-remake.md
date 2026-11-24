# Valkyrie Firmware — De-Valkyrie Remake Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Erase every Fox/Valkyrie trace (visible + source) from the firmware and APK and re-home it under Valkyrie, feature-for-feature identical, with safe reliability hardening folded in.

**Architecture:** Mechanical but delicate rename refactor over the existing tree. Shared Flipper base is untouched. Work proceeds in phases; the build must stay green and `grep -i fox` must trend to zero between phases. App-ID renames cascade into SD paths, so an on-device migration + the permanent plugin-ship fix land together.

**Tech Stack:** Flipper F7 fbt/SCons firmware (C), Android/Kotlin APK (Gradle), PowerShell + WSL-Kali build host.

**Spec:** `docs/superpowers/specs/2026-11-15-valkyrie-remake-design.md`

## Global Constraints
- Feature parity is absolute: no app/decoder/menu/plugin may change behavior. All 52 embedded plugins must remain on SD.
- Build host: **WSL Kali** (`fbt`) — Windows toolchain is blocked by Smart App Control (WinError 4551). `/mnt/c` builds are slow; expect long resource/dist phases.
- Do NOT change USB VID/PID, DFU descriptors, or the update magic — only the human-readable product/version/brand strings.
- Every edit to **shared (non-FAP) firmware** files is copied to `OneDrive\Desktop\core firmware changes` (archive rule).
- Rename convention: `fox`→`valkyrie`, `Fox`→`Valkyrie`, `VALKYRIE`/`FOX`→`VALKYRIE`, `Valkyrie`→`Valkyrie`, `com.valkyrie`→`com.valkyrie`.
- Device paths via PowerShell `storage.py` (Git-Bash mangles `/ext`); storage.py exits nonzero on success — verify by listing counts, not exit code.
- Verification per phase = (a) `fbt` build exits 0, (b) scoped `grep -i fox` returns only the known-OUT noise, (c) where applicable, on-device check.

## Review Focus
- **Orphaned SD data after app-ID rename** — a renamed app finds an empty `/ext/apps_{data,assets}/<newid>`; the migration (Task 7) must move the old folder or the app silently loses saved data (dolphin_valkyrie animations, proto_pirate keystore, nfc dumps). → tested in Task 7.
- **Dangling references after dir move** — a `.fam`/SConscript glob or `#include` still pointing at `applications/fox/...` breaks the build. → tested each Task 5 cluster by build.
- **Stale FAP on SD** — old `valkyrie_*.fap` left on card shows a duplicate/ghost menu entry next to the new `valkyrie_*.fap`. → tested in Task 7 (remove-old step).
- **Embedded plugins missing again** — the root `fbt_extapps.py` bug re-drops plugins on a clean build. → fixed + tested in Task 6.
- **USB/DFU regression** — scrubbing `furi_hal_usb.c` strings accidentally touches a descriptor and breaks enumeration. → tested in Task 2 (device re-enumerates + CLI responds).

---

### Task 1: Inventory freeze + OUT-list guard
**Files:** Create `docs/superpowers/plans/valkyrie-rename-map.md` (the canonical fox→valkyrie mapping for app IDs, dirs, symbols, assets, paths).
**Interfaces:** Produces the mapping table every later task reads.

- [ ] **Step 1 (verify current state):** `grep -ri fox` scoped to source globs (`*.c,*.h,*.fam,*.py,*.scons,*.html,*.kt,*.kts,*.xml`), excluding `build/ .cxx/ *.log toolchain/ _fox*_extract/`. Record the baseline hit count.
- [ ] **Step 2:** Write `valkyrie-rename-map.md`: every `valkyrie_*` app ID → `valkyrie_*`; `valkyriehub`→`valkyriehub`, `valkyriedeflock`→`valkyriedeflock`, `foxapps`→`valkyrieapps`, `dolphin_valkyrie`→`dolphin_valkyrie`, `*_ValkyrieEdition`→`*_Valkyrie`; `valkyrie_theme`→`valkyrie_theme`; `applications/fox`→`applications/valkyrie`; asset dirs. Fox-free IDs (proto_pirate, subghz_*, hue_remote, csight, tagtinker, ffb, ommonous_beep, pp_*) stay as-is.
- [ ] **Step 3 (checkpoint):** mapping covers every baseline hit's target. No build.

### Task 2: Shared branding strings (no structural change)
**Files:** Modify `scripts/version.py`, `targets/f7/furi_hal/furi_hal_usb.c`, `targets/f7/furi_hal/furi_hal_info.c`, `applications/system/updater/views/updater_main.c`, `applications/services/loader/loader_menu.c`, `loader_main_menu_layout.{c,h}`, `applications/services/namechanger/namechanger.c`, `fbt_options.py`, `Valkyrie_Help.html`→`Valkyrie_Help.html`, `ValkyrieESP32_Help.html`→`Valkyrie_ESP32_Help.html`.
**Interfaces:** Produces Valkyrie brand strings; no symbol/path changes yet.

- [ ] **Step 1:** Replace Valkyrie/Fox brand strings only (product name, version tag, device-info, updater banner, help HTML title/body). Leave USB descriptors/IDs untouched.
- [ ] **Step 2 (build):** `fbt` → exit 0.
- [ ] **Step 3 (verify strings):** rebuild device-info/version shows "Valkyrie"; grep these files for `fox` → 0.
- [ ] **Step 4 (archive):** copy the touched shared files to `OneDrive\Desktop\core firmware changes`.

### Task 3: Theme + icon assets
**Files:** Rename `applications/services/gui/modules/valkyrie_theme.{c,h}`→`valkyrie_theme.{c,h}` + update `#include`s and the gui SConscript/refs; `assets/icons/Fox/`→`assets/icons/Valkyrie/`; `assets/fox/`→`assets/valkyrie/`; `scripts/flipper/assets/fox.py`→`valkyrie.py`; rename scattered `valkyrie_*.png` app icons + update `.fam`/`icon=` refs.
**Interfaces:** Consumes mapping (Task 1). Produces `valkyrie_theme` symbol + Valkyrie icon paths used by Task 5 apps.

- [ ] **Step 1:** Rename theme files + symbols (`valkyrie_theme_*`→`valkyrie_theme_*`); update all includers.
- [ ] **Step 2:** Rename icon dirs/files; update every `icon=`/`I_` reference + icon manifests.
- [ ] **Step 3 (build):** `fbt` (regenerates icon headers) → exit 0.
- [ ] **Step 4 (verify):** grep theme+assets scope for `fox` → 0; `./build/.../assets` icon headers reference Valkyrie names.
- [ ] **Step 5 (archive):** theme module (shared) → archive dir.

### Task 4: `valkyrie_setup` settings app
**Files:** `applications/settings/valkyrie_setup/`→`applications/settings/valkyrie_setup/`; rename app ID, internal symbols, strings (~69 hits); update settings-menu registration.
**Interfaces:** Consumes mapping. Produces `valkyrie_setup` app ID (Task 7 migrates its `/ext/.../valkyrie_setup` data if any).

- [ ] **Step 1:** Move dir, rename ID + symbols + strings.
- [ ] **Step 2 (build):** `fbt` → exit 0.
- [ ] **Step 3 (verify):** app appears in Settings as Valkyrie; grep scope → 0.
- [ ] **Step 4 (archive):** if it edits any shared settings registration file → archive.

### Task 5: `applications/fox` → `applications/valkyrie` (clustered)
**Files:** Move the whole dir; per-app rename of folder, source filenames, internal symbols, app IDs per map; update root `applications/fox/application.fam` (`foxapps`) + any top-level SConscript glob + `fbt_options` app-dir references.
**Interfaces:** Consumes mapping + Task 3 assets/theme. Produces the final `valkyrie_*` app IDs that Task 7 migrates on-device.

Do in clusters, **build after each** (fail isolates to the cluster just touched):
- [ ] **Step 1:** Repoint the app-dir registration (`applications/fox`→`applications/valkyrie`) + root `.fam`. Build → exit 0 (apps still fox-named internally, dir moved).
- [ ] **Step 2 (cluster A — ESP32/IO group):** `valkyrie_io, valkyrie_nfc_io, valkyrie_subghz_io, valkyrie_subghz_grabber, valkyrie_marauder_io, valkyrie_esp32_*`. Rename IDs/symbols/files. Build → exit 0.
- [ ] **Step 3 (cluster B — media/usb/file):** `valkyrie_media_usb, valkyrie_mp3_usb, valkyrie_file_browser(ffb), valkyrie_file_downloader, valkyrie_update_downloader, valkyrie_import_settings, valkyrie_xbm_converter`. Build → exit 0.
- [ ] **Step 4 (cluster C — RF/tools):** `valkyrie_tpms, valkyrie_rf_jammer, valkyrie_hitag2_hell, valkyrie_freqmod_helper, valkyrie_ram_monitor`. Build → exit 0.
- [ ] **Step 5 (cluster D — UI/chat/misc):** `valkyrie_ui, valkyrie_chat, valkyrie_chill, valkyrie_ai_chat, valkyrie_portal, valkyrie_lab, valkyriehub, valkyriedeflock, dolphin_valkyrie, valkyrie_chameleon, *_ValkyrieEdition`. Build → exit 0.
- [ ] **Step 6 (verify):** `grep -i fox` over `applications/` → only intentional OUT noise; full `fbt` → exit 0; FAP count unchanged vs baseline (122).
- [ ] **Step 7 (archive):** any shared file touched (loader/menu registration) → archive dir.

### Task 6: Permanent embedded-plugin ship fix (reliability)
**Files:** `scripts/fbt_tools/fbt_extapps.py` (fal_embedded branch); retire `scripts/ship_embedded_plugins.py` once native shipping works.
**Interfaces:** Produces `resources/apps_assets/<app>/plugins/*.fal` natively on `fbt resources`.

- [ ] **Step 1 (reproduce):** clean `fbt resources`; confirm `resources/apps_assets` is empty of embedded plugins (the bug) — this is the failing check.
- [ ] **Step 2:** Fix the fal_embedded branch so it appends a resources dist-entry (deployable = parent.is_default_deployable, path `apps_assets/<parent>/plugins/<compact>`) at the point `__generate_resources_dist_entries` will see it — diagnose why the prior append didn't reach the tree (ordering), don't re-guess.
- [ ] **Step 3 (verify):** clean `fbt resources`; `resources/apps_assets` now contains all embedded plugins (expect ≥52 incl. `nfc_valkyrie-felica` equivalent). Manifest regenerated.
- [ ] **Step 4 (archive):** fbt_extapps.py → archive dir; note retirement of workaround in the nfc_felica memory.

### Task 7: On-device SD migration + deploy
**Files:** Create `scripts/valkyrie_migrate_sd.py` (host-side, PowerShell-driven storage.py): for each `fox*`→`valkyrie*` ID, move `/ext/apps_{data,assets}/<old>`→`<new>`, remove old `valkyrie_*.fap` under `/ext/apps/*`.
**Interfaces:** Consumes final app-ID map (Task 5) + built resources (Task 6).

- [ ] **Step 1 (pre-check):** list `/ext/apps_assets`, `/ext/apps_data`, `/ext/apps` old fox IDs present (baseline).
- [ ] **Step 2:** Flash the Valkyrie firmware + resources (staged, targeted push for large resources per prior freeze lesson — avoid the 15 MB one-shot that wedged USB).
- [ ] **Step 3:** Run migration: rename old SD folders to new IDs; delete orphaned `valkyrie_*.fap`.
- [ ] **Step 4 (verify):** every `valkyrie_*` app finds its data; `grep`-equivalent listing of `/ext` shows no `fox*` dirs/faps; dolphin animations load; proto_pirate keystore present; all 52 plugins present.

### Task 8: APK namespace rename
**Files:** `valkyrie-apk`: `app/build.gradle.kts` (applicationId+namespace), `settings.gradle.kts`, move `app/src/main/java/com/valkyrie/` → `com/valkyrie/`, all `package`/`import com.valkyrie`→`com.valkyrie`, `AndroidManifest.xml`, `res/values/{themes,colors,strings}.xml`, BuildConfig refs.
**Interfaces:** Standalone; consumes nothing from firmware tasks.

- [ ] **Step 1:** Rename package dirs + every `com.valkyrie`→`com.valkyrie`; update applicationId/namespace; scrub visible app name/strings.
- [ ] **Step 2 (build):** `gradlew :app:assembleDebug` → BUILD SUCCESSFUL.
- [ ] **Step 3 (verify):** `grep -i fox` over `app/src` → 0; APK manifest shows `com.valkyrie.companion`.
- [ ] **Step 4 (deploy):** `adb install -r` the new APK over wireless ADB; launch, confirm device connects; then uninstall old `com.valkyrie.companion`.

### Task 9: Full parity verification + final sweep
**Files:** none (verification).
- [ ] **Step 1:** Repo-wide `grep -i fox` (both trees, scoped) → zero non-OUT hits. Record it.
- [ ] **Step 2:** Clean `fbt` from scratch → exit 0; package via `update.py`.
- [ ] **Step 3:** On-device smoke test checklist: boot screen = Valkyrie; device-info = Valkyrie; representative app per cluster opens; NFC read (felica plugin loads); one SubGHz decode; RX opens; proto_pirate runs.
- [ ] **Step 4:** Update memory (`project_valkyrie_firmware`, nfc_felica, chameleon) with the rename + retired workaround. Report honestly; mark anything not on-device-verified as unverified.

## Self-Review notes
- Spec coverage: scope A–H all mapped (A→T5, B→T4, C→T3, D→T2, E→T3, F→T2, G→T7, H→T8). Reliability fix → T6. ✓
- Risk/Review-Focus items each pinned to a task (T7 orphan/stale, T5 dangling refs, T6 plugins, T2 USB). ✓
- Proportion: plan is phase-level because the work is mechanical mass-rename; per-file bodies would be a transcript. Each task's checkable result is build-exit-0 + scoped-grep-0. ✓
