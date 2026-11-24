# Valkyrie rename map (Task 1 deliverable)

Canonical, ordered, case-aware replacement applied to tracked paths + text:
`Valkyrie→Valkyrie`, `VALKYRIE→VALKYRIE`, `valkyrie→valkyrie`, `ValkyrieESP32→ValkyrieESP32`,
then `Fox→Valkyrie`, `FOX→VALKYRIE`, `fox→valkyrie`.

## App-ID effects (valkyrie_* → valkyrie_*)
valkyrie_io→valkyrie_io, valkyrie_nfc_io→valkyrie_nfc_io, valkyrie_subghz_io→valkyrie_subghz_io,
valkyrie_subghz_grabber→valkyrie_subghz_grabber, valkyrie_marauder_io→valkyrie_marauder_io,
valkyrie_esp32_terminal/flasher/detector→valkyrie_esp32_*, valkyrie_media_usb→valkyrie_media_usb,
valkyrie_mp3_usb→valkyrie_mp3_usb, valkyrie_file_downloader→valkyrie_file_downloader,
valkyrie_update_downloader→valkyrie_update_downloader, valkyrie_import_settings→valkyrie_import_settings,
valkyrie_xbm_converter→valkyrie_xbm_converter, valkyrie_tpms→valkyrie_tpms, valkyrie_rf_jammer→valkyrie_rf_jammer,
valkyrie_hitag2_hell→valkyrie_hitag2_hell, valkyrie_freqmod_helper→valkyrie_freqmod_helper,
valkyrie_ram_monitor→valkyrie_ram_monitor, valkyrie_ui→valkyrie_ui, valkyrie_chat→valkyrie_chat,
valkyrie_chill→valkyrie_chill, valkyrie_ai_chat→valkyrie_ai_chat, valkyrie_portal→valkyrie_portal,
valkyrie_lab→valkyrie_lab, valkyrie_chameleon→valkyrie_chameleon, valkyriehub→valkyriehub,
valkyriedeflock→valkyriedeflock, foxapps→valkyrieapps, dolphin_valkyrie→dolphin_valkyrie,
valkyrie_setup→valkyrie_setup. Dir move: applications/fox→applications/valkyrie;
TagTinker_ValkyrieEdition→TagTinker_ValkyrieEdition (appid tagtinker unchanged),
CSIght_ValkyrieEdition→CSIght_ValkyrieEdition (appid csight unchanged).
Module: valkyrie_theme→valkyrie_theme. Assets: assets/fox→assets/valkyrie, assets/icons/Fox→assets/icons/Valkyrie.

## Unchanged (already fox-free)
proto_pirate, am_def/am_vag/fm_def/fm_f4/fm_honda1, pp_* , tx_*, tagtinker, csight,
subghz_frequency_analyzer, subghz_modulation_analyzer, subghz_keeloq_tool,
subghz_raw_edit, hue_remote, ommonous_beep, ffb.

## Protected tokens (contain "fox" but NOT brand — left verbatim)
`Firefox`/`firefox` (browser, in help HTML + valkyrie_chill fun_facts).

## Excluded from content rewrite (upstream vendor — false positives)
lib/mbedtls (certs), lib/stm32wb_copro, lib/stm32wb_hal, lib/stm32wb_cmsis,
lib/libusb_stm32, lib/mlib ("Edward A. Fox" citation). Kept (real Valkyrie edits):
lib/subghz, lib/update_util (VALKYRIE_STATE_FILE_NAME macro; value `.dolphin.state` unchanged),
lib/flipper_application.

## Functional care-points (verified safe or migration-handled)
- `/ext/apps_data/valkyrie_companion/…` (capture_sound) → valkyrie_companion — SD migration (Task 7).
- `"Valkyrie SubGhz Predefined"` file-header magic → "Valkyrie SubGhz Predefined"; shipped predefined file regenerated with new header (verify Task 9).
- `VALKYRIE_CC1101_EXT_STATUS_PATH`, `VALKYRIE_PSA_SEEDS_PATH` — identifier only; path VALUES contain no "fox".
- USB VID/PID/descriptors untouched (only product-name string).
