#include "../nfc_app_i.h"
#include <furi_ble/central.h>

enum SubmenuIndex {
    SubmenuIndexRead,
    SubmenuIndexDetectReader,
    SubmenuIndexSaved,
    SubmenuIndexFuzzer,
    SubmenuIndexExtraAction,
    SubmenuIndexAddManually,
    SubmenuIndexChameleon,
    SubmenuIndexDebug,
};

void nfc_scene_start_submenu_callback(void* context, uint32_t index) {
    NfcApp* nfc = context;

    view_dispatcher_send_custom_event(nfc->view_dispatcher, index);
}

void nfc_scene_start_on_enter(void* context) {
    NfcApp* nfc = context;
    Submenu* submenu = nfc->submenu;

    nfc_cli_soft_unlock(nfc);

    // Returning from the Chameleon-over-BLE flow: end the central session and
    // restore peripheral advertising we suspended for scanning.
    if(chameleon_ble_is_connected(nfc->chameleon)) {
        chameleon_ble_disconnect(nfc->chameleon);
    }
    if(nfc->chameleon_adv_suspended) {
        ble_central_deinit(); // release the central role allocated for scanning
        furi_hal_bt_start_advertising();
        nfc->chameleon_adv_suspended = false;
    }

    if(nfc->startup_holder) {
        view_holder_set_view(nfc->startup_holder, NULL);
        view_holder_free(nfc->startup_holder);
        nfc->startup_holder = NULL;
    }
    if(nfc->startup_loading) {
        loading_free(nfc->startup_loading);
        nfc->startup_loading = NULL;
    }

    furi_string_reset(nfc->file_name);
    nfc_device_clear(nfc->nfc_device);
    iso14443_3a_reset(nfc->iso14443_3a_edit_data);

    nfc_detected_protocols_reset(nfc->detected_protocols);

    submenu_add_item(submenu, "Read", SubmenuIndexRead, nfc_scene_start_submenu_callback, nfc);
    submenu_add_item(
        submenu,
        "Extract MFC Keys",
        SubmenuIndexDetectReader,
        nfc_scene_start_submenu_callback,
        nfc);
    submenu_add_item(submenu, "Saved", SubmenuIndexSaved, nfc_scene_start_submenu_callback, nfc);
    submenu_add_item(submenu, "Fuzzer", SubmenuIndexFuzzer, nfc_scene_start_submenu_callback, nfc);
    submenu_add_item(
        submenu, "Extra Actions", SubmenuIndexExtraAction, nfc_scene_start_submenu_callback, nfc);
    submenu_add_item(
        submenu, "Add Manually", SubmenuIndexAddManually, nfc_scene_start_submenu_callback, nfc);
    submenu_add_item(
        submenu,
        "Connect to Chameleon Ultra",
        SubmenuIndexChameleon,
        nfc_scene_start_submenu_callback,
        nfc);

    if(furi_hal_rtc_is_flag_set(FuriHalRtcFlagDebug)) {
        submenu_add_item(
            submenu, "Debug", SubmenuIndexDebug, nfc_scene_start_submenu_callback, nfc);
    }

    submenu_set_selected_item(
        submenu, scene_manager_get_scene_state(nfc->scene_manager, NfcSceneStart));

    if(storage_common_exists(nfc->storage, NFC_FOCUS_MENU_MARKER_PATH)) {
        submenu_set_selected_item(submenu, SubmenuIndexDetectReader);
        storage_simply_remove(nfc->storage, NFC_FOCUS_MENU_MARKER_PATH);
    }

    if(storage_common_exists(nfc->storage, NFC_FOCUS_FUZZER_MARKER_PATH)) {
        submenu_set_selected_item(submenu, SubmenuIndexFuzzer);
        storage_simply_remove(nfc->storage, NFC_FOCUS_FUZZER_MARKER_PATH);
    }

    view_dispatcher_switch_to_view(nfc->view_dispatcher, NfcViewMenu);
}

bool nfc_scene_start_on_event(void* context, SceneManagerEvent event) {
    NfcApp* nfc = context;
    bool consumed = false;

    if(event.type == SceneManagerEventTypeCustom) {
        consumed = true;
        if(event.event == SubmenuIndexRead) {
            scene_manager_next_scene(nfc->scene_manager, NfcSceneDetect);
        } else if(event.event == SubmenuIndexDetectReader) {
            nfc_run_mfkey_collector(nfc, NULL);
        } else if(event.event == SubmenuIndexSaved) {
            scene_manager_next_scene(nfc->scene_manager, NfcSceneFileSelect);
        } else if(event.event == SubmenuIndexFuzzer) {
            nfc_run_mifare_fuzzer(nfc);
        } else if(event.event == SubmenuIndexExtraAction) {
            scene_manager_next_scene(nfc->scene_manager, NfcSceneExtraActions);
        } else if(event.event == SubmenuIndexAddManually) {
            scene_manager_next_scene(nfc->scene_manager, NfcSceneSetType);
        } else if(event.event == SubmenuIndexChameleon) {
            scene_manager_next_scene(nfc->scene_manager, NfcSceneChameleonScan);
        } else if(event.event == SubmenuIndexDebug) {
            scene_manager_next_scene(nfc->scene_manager, NfcSceneDebug);
        } else {
            consumed = false;
        }
        if(consumed) {
            scene_manager_set_scene_state(nfc->scene_manager, NfcSceneStart, event.event);
        }
    }
    return consumed;
}

void nfc_scene_start_on_exit(void* context) {
    NfcApp* nfc = context;

    submenu_reset(nfc->submenu);
}
