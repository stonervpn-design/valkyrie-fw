#include "../nfc_app_i.h"
#include "../helpers/chameleon_ble/chameleon_cmd.h"
#include <stdio.h>

// Two-state: state 0 scans the source EM410x on the CU reader; state 1 (after
// the user swaps in a blank T5577) writes that id to the T5577.
typedef enum {
    ChameleonWriteStateScan = 0,
    ChameleonWriteStateWrite = 1,
} ChameleonWriteState;

typedef enum {
    ChameleonWriteMenuScan = 0,
    ChameleonWriteMenuWrite = 0,
    ChameleonWriteEventScan = 0x3400,
    ChameleonWriteEventWrite = 0x3401,
} ChameleonWriteEvent;

static void nfc_scene_chameleon_write_cb(void* context, uint32_t index) {
    NfcApp* nfc = context;
    view_dispatcher_send_custom_event(nfc->view_dispatcher, index);
}

static void cu_popup(NfcApp* nfc, const char* header, const char* text) {
    Popup* popup = nfc->popup;
    popup_reset(popup);
    popup_set_header(popup, header, 64, 22, AlignCenter, AlignCenter);
    popup_set_text(popup, text, 64, 42, AlignCenter, AlignCenter);
    view_dispatcher_switch_to_view(nfc->view_dispatcher, NfcViewPopup);
}

void nfc_scene_chameleon_write_on_enter(void* context) {
    NfcApp* nfc = context;
    scene_manager_set_scene_state(nfc->scene_manager, NfcSceneChameleonWrite, ChameleonWriteStateScan);
    Submenu* submenu = nfc->submenu;
    submenu_reset(submenu);
    submenu_set_header(submenu, "Clone EM410x -> T5577");
    submenu_add_item(
        submenu, "Scan source EM410x", ChameleonWriteMenuScan, nfc_scene_chameleon_write_cb, nfc);
    view_dispatcher_switch_to_view(nfc->view_dispatcher, NfcViewMenu);
}

bool nfc_scene_chameleon_write_on_event(void* context, SceneManagerEvent event) {
    NfcApp* nfc = context;
    bool consumed = false;
    uint32_t state = scene_manager_get_scene_state(nfc->scene_manager, NfcSceneChameleonWrite);

    if(event.type != SceneManagerEventTypeCustom) return false;

    if(event.event == ChameleonWriteEventScan) {
        uint16_t st = 0, rl = 0;
        uint8_t reader = 1; // CU must be in reader mode to scan/write a tag
        chameleon_ble_exchange(
            nfc->chameleon, CU_CMD_CHANGE_DEVICE_MODE, &reader, 1, &st, NULL, 0, NULL, 2500);
        uint8_t raw[16];
        bool ok = chameleon_ble_exchange(
                      nfc->chameleon, CU_CMD_EM410X_SCAN, NULL, 0, &st, raw, sizeof(raw), &rl, 3000) &&
                  st == CU_STATUS_LF_TAG_OK && rl >= 7;
        if(ok) {
            memcpy(nfc->chameleon_scratch, &raw[2], 5); // EM id
            nfc->chameleon_scratch_len = 5;
            scene_manager_set_scene_state(
                nfc->scene_manager, NfcSceneChameleonWrite, ChameleonWriteStateWrite);
            Submenu* submenu = nfc->submenu;
            submenu_reset(submenu);
            char hdr[40];
            snprintf(
                hdr,
                sizeof(hdr),
                "ID %02X%02X%02X%02X%02X",
                nfc->chameleon_scratch[0],
                nfc->chameleon_scratch[1],
                nfc->chameleon_scratch[2],
                nfc->chameleon_scratch[3],
                nfc->chameleon_scratch[4]);
            submenu_set_header(submenu, hdr);
            submenu_add_item(
                submenu,
                "Place T5577, write",
                ChameleonWriteMenuWrite,
                nfc_scene_chameleon_write_cb,
                nfc);
            view_dispatcher_switch_to_view(nfc->view_dispatcher, NfcViewMenu);
        } else {
            cu_popup(nfc, "No EM410x", "Place source on CU,\nBack to retry");
        }
        return true;
    }

    if(event.event == ChameleonWriteEventWrite) {
        uint8_t req[13];
        memcpy(req, nfc->chameleon_scratch, 5); // id[5]
        memset(&req[5], 0, 8); // new_key[4]=0, old_keys[4]=0 (blank tag)
        uint16_t st = 0;
        bool ok =
            chameleon_ble_exchange(
                nfc->chameleon, CU_CMD_EM410X_WRITE_TO_T55XX, req, sizeof(req), &st, NULL, 0, NULL, 4000) &&
            st == CU_STATUS_LF_TAG_OK; // T5577 write is an LF op: CU returns LF_TAG_OK, not SUCCESS
        if(ok) {
            cu_popup(nfc, "T5577 written", "EM410x cloned");
        } else {
            cu_popup(nfc, "Write failed", "Blank T5577?\nBack to retry");
        }
        return true;
    }

    if(state == ChameleonWriteStateScan && event.event == ChameleonWriteMenuScan) {
        cu_popup(nfc, "Reading", "Scanning EM410x...");
        view_dispatcher_send_custom_event(nfc->view_dispatcher, ChameleonWriteEventScan);
        consumed = true;
    } else if(state == ChameleonWriteStateWrite && event.event == ChameleonWriteMenuWrite) {
        cu_popup(nfc, "Writing", "Writing T5577...");
        view_dispatcher_send_custom_event(nfc->view_dispatcher, ChameleonWriteEventWrite);
        consumed = true;
    }
    return consumed;
}

void nfc_scene_chameleon_write_on_exit(void* context) {
    NfcApp* nfc = context;
    submenu_reset(nfc->submenu);
    popup_reset(nfc->popup);
}
