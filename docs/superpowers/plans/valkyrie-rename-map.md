# Valkyrie rename map (Task 1 deliverable)

Canonical, ordered, case-aware replacement applied to tracked paths + text:
`FoxFW→Valkyrie`, `FOXFW→VALKYRIE`, `foxfw→valkyrie`, `FoxESP32→ValkyrieESP32`,
then `Fox→Valkyrie`, `FOX→VALKYRIE`, `fox→valkyrie`.

## App-ID effects (fox_* → valkyrie_*)
fox_io→valkyrie_io, fox_nfc_io→valkyrie_nfc_io, fox_subghz_io→valkyrie_subghz_io,
fox_subghz_grabber→valkyrie_subghz_grabber, fox_marauder_io→valkyrie_marauder_io,
fox_esp32_terminal/flasher/detector→valkyrie_esp32_*, fox_media_usb→valkyrie_media_usb,
fox_mp3_usb→valkyrie_mp3_usb, fox_file_downloader→valkyrie_file_downloader,
fox_update_downloader→valkyrie_update_downloader, fox_import_settings→valkyrie_import_settings,
fox_xbm_converter→valkyrie_xbm_converter, fox_tpms→valkyrie_tpms, fox_rf_jammer→valkyrie_rf_jammer,
fox_hitag2_hell→valkyrie_hitag2_hell, fox_freqmod_helper→valkyrie_freqmod_helper,
fox_ram_monitor→valkyrie_ram_monitor, fox_ui→valkyrie_ui, fox_chat→valkyrie_chat,
fox_chill→valkyrie_chill, fox_ai_chat→valkyrie_ai_chat, fox_portal→valkyrie_portal,
fox_lab→valkyrie_lab, fox_chameleon→valkyrie_chameleon, foxhub→valkyriehub,
foxdeflock→valkyriedeflock, foxapps→valkyrieapps, dolphin_fox→dolphin_valkyrie,
fox_setup→valkyrie_setup. Dir move: applications/fox→applications/valkyrie;
TagTinker_FoxEdition→TagTinker_ValkyrieEdition (appid tagtinker unchanged),
CSIght_FoxEdition→CSIght_ValkyrieEdition (appid csight unchanged).
Module: fox_theme→valkyrie_theme. Assets: assets/fox→assets/valkyrie, assets/icons/Fox→assets/icons/Valkyrie.

## Unchanged (already fox-free)
proto_pirate, am_def/am_vag/fm_def/fm_f4/fm_honda1, pp_* , tx_*, tagtinker, csight,
subghz_frequency_analyzer, subghz_modulation_analyzer, subghz_keeloq_tool,
subghz_raw_edit, hue_remote, ommonous_beep, ffb.

## Protected tokens (contain "fox" but NOT brand — left verbatim)
`Firefox`/`firefox` (browser, in help HTML + fox_chill fun_facts).

## Excluded from content rewrite (upstream vendor — false positives)
lib/mbedtls (certs), lib/stm32wb_copro, lib/stm32wb_hal, lib/stm32wb_cmsis,
lib/libusb_stm32, lib/mlib ("Edward A. Fox" citation). Kept (real FoxFW edits):
lib/subghz, lib/update_util (FOX_STATE_FILE_NAME macro; value `.dolphin.state` unchanged),
lib/flipper_application.

## Functional care-points (verified safe or migration-handled)
- `/ext/apps_data/fox_companion/…` (capture_sound) → valkyrie_companion — SD migration (Task 7).
- `"FoxFW SubGhz Predefined"` file-header magic → "Valkyrie SubGhz Predefined"; shipped predefined file regenerated with new header (verify Task 9).
- `FOX_CC1101_EXT_STATUS_PATH`, `FOX_PSA_SEEDS_PATH` — identifier only; path VALUES contain no "fox".
- USB VID/PID/descriptors untouched (only product-name string).
