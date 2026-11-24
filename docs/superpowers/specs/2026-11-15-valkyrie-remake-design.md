# Valkyrie Firmware — Full De-Valkyrie Remake + Reliability Hardening

**Date:** 2026-11-15
**Owner:** user (rubberman056)
**Status:** awaiting approval

## Intent / why
The user wants Valkyrie to stand as its own firmware — not Valkyrie with a new
name. Every trace of "Fox"/"Valkyrie" must be gone, visible *and* in the source,
so a recursive `grep -i fox` over the firmware tree and the APK returns nothing
Fox-branded. The firmware must remain **feature-for-feature identical** (same
apps, decoders, RX, presets, NFC/Chameleon tooling, menus, all 52 embedded
plugins). As each area is touched, fold in **safe reliability improvements** so
Valkyrie comes out better than Valkyrie, not merely renamed. Bigger / new-feature
ideas are flagged for explicit approval, never built unprompted.

## Honest boundary (what "from the ground up" really means here)
A Flipper firmware is ~95% shared upstream base (HAL, services, NFC/SubGHz/RFID
stacks) that Valkyrie itself inherited. That is **not** Fox code and will not be
rewritten — doing so would only reintroduce bugs. What IS Fox, and what gets
fully erased and re-homed under Valkyrie, is everything below.

## Goals
- `grep -i fox` over `valkyrie-firmware` + `valkyrie-apk` (excluding build
  artifacts, upstream `toolchain/` terminfo, and the external `_fox*_extract`
  reference dirs) returns **zero** Fox-branding hits.
- Feature parity: every app/decoder/menu/plugin behaves identically; all 52
  embedded plugins present on SD.
- Clean build, flashes, verified on the user's device.
- Reliability improvements landed where touched (see below).

## Non-goals
- Rewriting the shared upstream Flipper base.
- Adding new user-facing features (bigger ideas get flagged, not built).
- Changing the behaviour or UX of any existing feature.

## Anti-goals (failure even if it "technically works")
- Breaking the build or any feature during the rename.
- Orphaning SD data so a renamed app can't find its assets/settings.
- Losing the 52-embedded-plugin fix / reintroducing missing plugins.
- Claiming done without on-device verification (per no-overstate rule).

## Scope inventory (the real Fox surface)
**A. `applications/fox/` — 39 apps** (the bulk of Fox-specific features). Dir,
per-app source, internal symbols, app IDs, and icons. App IDs containing "fox":
`valkyrie_ui, valkyrie_tpms, valkyrie_subghz_io, valkyrie_update_downloader, valkyrie_xbm_converter,
valkyrie_chill, valkyrie_chat, valkyrie_chameleon, valkyrie_ai_chat, valkyriehub, valkyriedeflock,
valkyrie_subghz_grabber, valkyrie_file_downloader, valkyrie_esp32_terminal, valkyrie_esp32_flasher,
valkyrie_esp32_detector, valkyrie_rf_jammer, valkyrie_ram_monitor, valkyrie_hitag2_hell, valkyrie_lab,
valkyrie_nfc_io, foxapps, valkyrie_media_usb, valkyrie_mp3_usb, valkyrie_io, valkyrie_import_settings,
dolphin_valkyrie, valkyrie_freqmod_helper, valkyrie_portal, valkyrie_marauder_io`. Fox-free IDs that
still live under the Fox dir: `proto_pirate, am_def/am_vag/fm_*, pp_*, tagtinker,
csight, subghz_frequency_analyzer, subghz_modulation_analyzer, subghz_keeloq_tool,
subghz_raw_edit, hue_remote, ommonous_beep, ffb`. Two `*_ValkyrieEdition` dirs.
**B. `applications/settings/valkyrie_setup/`** — settings app (~69 string hits).
**C. `applications/services/gui/modules/valkyrie_theme.{c,h}`** — core GUI theme module (referenced by gui).
**D. Branding in shared code:** `scripts/version.py` (VALKYRIE), `targets/.../furi_hal_usb.c` (USB product name — user-visible), `targets/f7/furi_hal/furi_hal_info.c` (device-info), `applications/system/updater/views/updater_main.c`, `applications/services/loader/loader_menu.c` + `loader_main_menu_layout.{c,h}`, `applications/services/namechanger/namechanger.c`, `fbt_options.py`, scattered subghz/nfc references.
**E. Assets:** `assets/icons/Fox/`, `assets/fox/`, scattered `valkyrie_*.png` app icons (incl. in main apps nfc/infrared/lfrfid/ibutton/SubRATT), `scripts/flipper/assets/fox.py`.
**F. User-visible help:** `Valkyrie_Help.html`, `ValkyrieESP32_Help.html`.
**G. SD paths:** `/ext/apps_data/<foxid>`, `/ext/apps_assets/<foxid>` (incl. `dolphin_valkyrie` animations) — change when app IDs change.
**H. APK:** `com.valkyrie.companion` namespace — `applicationId`, `namespace`, package dirs, imports, `AndroidManifest`, `BuildConfig`, themes/colors string refs.

**Explicitly OUT (noise, not touched):** build logs (`*.log`), `build/` + `.cxx/`
generated artifacts, `toolchain/.../terminfo/f/fox` (upstream terminal type),
external `C:\Users\stone\_valkyrie_import_extract` / `_valkyrie_android_extract` (separate
reference extracts, not part of either project), historical `docs/.../specs` of the APK.

## Rename convention
`fox`→`valkyrie`, `Fox`→`Valkyrie`, `FOX`/`VALKYRIE`→`VALKYRIE`, `Valkyrie`→`Valkyrie`,
`com.valkyrie`→`com.valkyrie`. Applied per-context (identifiers, strings, paths,
filenames). Keep a mapping table so cross-references stay consistent.

## Phasing (build must stay green between phases)
1. **Inventory freeze** — this doc. (done)
2. **Shared branding strings** — version, USB product, device-info, updater,
   loader/namechanger, help HTML, fbt_options. Low risk, no structural change. Build + verify strings.
3. **Theme + assets** — `valkyrie_theme`→`valkyrie_theme`, `assets/icons/Fox`→`.../Valkyrie`, `valkyrie_*.png`→`valkyrie_*.png`, update refs. Build.
4. **`applications/fox` → `applications/valkyrie`** — dir move; per-app internal
   symbol + filename rename; app-ID rename (`valkyrie_X`→`valkyrie_X`); update
   SConscript/fam globs and all references. Done in small clusters, building between each.
5. **SD-path migration + permanent plugin build fix** — fix `fbt_extapps.py` so
   embedded plugins ship natively (retires `ship_embedded_plugins.py` workaround);
   migrate/retire old `/ext/apps_{data,assets}/<foxid>` folders on device.
6. **APK namespace** — `com.valkyrie`→`com.valkyrie`; rebuild; install.
7. **Full build → flash → on-device parity verification** (checklist of every app + NFC/SubGHz/RX smoke test).
8. **Reliability pass** — finish/verify the half-landed features (Capture Sound,
   RollJam fob-capture, RX) *only as hardening*, flagging anything that is really new.

## Reliability improvements folded in (safe only)
- Permanent `fbt_extapps.py` embedded-plugin shipping fix (root cause of missing SD plugins).
- Decoder false-positive hardening where a rename touches a decoder.
- Ensure `update.py` bundles `apps_assets` plugins so OTA doesn't leave them stale.
- Anything bigger → flagged for approval, not built.

## Risks
- **App-ID rename orphans SD data.** New IDs → new `/ext/apps_{data,assets}/<id>`
  folders; existing saved data/settings under old IDs won't be found. `dolphin_valkyrie`
  holds the dolphin animations. Mitigation: migrate old→new on device, or accept fresh. **(user decision)**
- **APK package rename = new app.** `com.valkyrie.companion` installs alongside the
  old `com.valkyrie.companion`; old pairing/settings don't carry over. **(user decision)**
- **USB product/VID strings** — scrub the product-name string only; do NOT change
  USB VID/PID (would break DFU/pairing/driver binding).
- **Scale** — hundreds of edits; strict build-between-phases discipline required.

## Decisions (RESOLVED 2026-11-15)
1. **App IDs:** FULL rename (`valkyrie_*`→`valkyrie_*`) **with on-device SD data
   migration** of old `/ext/apps_{data,assets}/<foxid>` folders to new names. Grep-clean, zero data loss.
2. **APK package:** FULL rename `com.valkyrie`→`com.valkyrie.companion`
   (applicationId, namespace, imports, manifest, BuildConfig). Installs as a new
   app; uninstall the old `com.valkyrie.companion` after verifying the new one works.
3. **Data migration:** migrate old SD folders to new names (not fresh).

## Left to the builder
- Exact Valkyrie name per app (keep the base name, swap the `fox` prefix/segment).
- Cluster ordering within phase 4.
- Mechanics of the SD migration script.
