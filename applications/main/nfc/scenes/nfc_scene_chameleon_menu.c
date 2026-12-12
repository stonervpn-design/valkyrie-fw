#include "../nfc_app_i.h"

// Placeholder hub. Task 3 adds Status/Slots; later tasks add Arm/Read/Write/
// Hitag2. For now it proves the connected session and offers Disconnect.
enum {
    ChameleonMenuIndexStatus,
    ChameleonMenuIndexSlots,
    ChameleonMenuIndexArm,
    ChameleonMenuIndexRead,
    ChameleonMenuIndexWrite,
    ChameleonMenuIndexHitag2,
    ChameleonMenuIndexMfc,
    ChameleonMenuIndexDisconnect,
};

static void nfc_scene_chameleon_menu_submenu_cb(void* context, uint32_t index) {
    NfcApp* nfc = context;
    view_dispatcher_send_custom_event(nfc->view_dispatcher, index);
}

void nfc_scene_chameleon_menu_on_enter(void* context) {
    NfcApp* nfc = context;
    Submenu* submenu = nfc->submenu;
    submenu_reset(submenu);
    submenu_set_header(submenu, "Chameleon Ultra");
    submenu_add_item(
        submenu, "Status", ChameleonMenuIndexStatus, nfc_scene_chameleon_menu_submenu_cb, nfc);
    submenu_add_item(
        submenu, "Slots", ChameleonMenuIndexSlots, nfc_scene_chameleon_menu_submenu_cb, nfc);
    submenu_add_item(
        submenu, "Arm Emulation", ChameleonMenuIndexArm, nfc_scene_chameleon_menu_submenu_cb, nfc);
    submenu_add_item(
        submenu, "Read -> Slot", ChameleonMenuIndexRead, nfc_scene_chameleon_menu_submenu_cb, nfc);
    submenu_add_item(
        submenu, "Write Tag", ChameleonMenuIndexWrite, nfc_scene_chameleon_menu_submenu_cb, nfc);
    submenu_add_item(
        submenu, "Hitag2 Fob Key", ChameleonMenuIndexHitag2, nfc_scene_chameleon_menu_submenu_cb, nfc);
    submenu_add_item(
        submenu, "MIFARE Classic crack", ChameleonMenuIndexMfc, nfc_scene_chameleon_menu_submenu_cb, nfc);
    submenu_add_item(
        submenu, "Disconnect", ChameleonMenuIndexDisconnect, nfc_scene_chameleon_menu_submenu_cb, nfc);
    view_dispatcher_switch_to_view(nfc->view_dispatcher, NfcViewMenu);
}

bool nfc_scene_chameleon_menu_on_event(void* context, SceneManagerEvent event) {
    NfcApp* nfc = context;
    bool consumed = false;

    if(event.type == SceneManagerEventTypeCustom) {
        if(event.event == ChameleonMenuIndexStatus) {
            scene_manager_next_scene(nfc->scene_manager, NfcSceneChameleonStatus);
            consumed = true;
        } else if(event.event == ChameleonMenuIndexSlots) {
            scene_manager_next_scene(nfc->scene_manager, NfcSceneChameleonSlots);
            consumed = true;
        } else if(event.event == ChameleonMenuIndexArm) {
            scene_manager_next_scene(nfc->scene_manager, NfcSceneChameleonArm);
            consumed = true;
        } else if(event.event == ChameleonMenuIndexRead) {
            scene_manager_next_scene(nfc->scene_manager, NfcSceneChameleonRead);
            consumed = true;
        } else if(event.event == ChameleonMenuIndexWrite) {
            scene_manager_next_scene(nfc->scene_manager, NfcSceneChameleonWrite);
            consumed = true;
        } else if(event.event == ChameleonMenuIndexHitag2) {
            scene_manager_next_scene(nfc->scene_manager, NfcSceneChameleonHitag2);
            consumed = true;
        } else if(event.event == ChameleonMenuIndexMfc) {
            scene_manager_next_scene(nfc->scene_manager, NfcSceneChameleonMfc);
            consumed = true;
        } else if(event.event == ChameleonMenuIndexDisconnect) {
            chameleon_ble_disconnect(nfc->chameleon);
            scene_manager_search_and_switch_to_previous_scene(nfc->scene_manager, NfcSceneStart);
            consumed = true;
        }
    } else if(event.type == SceneManagerEventTypeBack) {
        // Skip the scan scene; end the session straight back to Start.
        chameleon_ble_disconnect(nfc->chameleon);
        scene_manager_search_and_switch_to_previous_scene(nfc->scene_manager, NfcSceneStart);
        consumed = true;
    }

    return consumed;
}

void nfc_scene_chameleon_menu_on_exit(void* context) {
    NfcApp* nfc = context;
    submenu_reset(nfc->submenu);
}
