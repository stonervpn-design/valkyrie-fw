#include "../nfc_app_i.h"
#include "../helpers/chameleon_ble/chameleon_cmd.h"
#include <stdio.h>

// Two-state scene: state 0 picks HF/LF and scans; state 1 picks the target slot
// and pushes the scanned tag into it.
typedef enum {
    ChameleonReadStatePickMode = 0,
    ChameleonReadStatePickSlot = 1,
} ChameleonReadState;

typedef enum {
    ChameleonReadMenuLf = 0, // state 0 submenu indices
    ChameleonReadMenuHf = 1,
    ChameleonReadMenuNtag = 2,
    ChameleonReadEventScan = 0x3000,
    ChameleonReadEventPush = 0x3001,
} ChameleonReadEvent;

static void nfc_scene_chameleon_read_cb(void* context, uint32_t index) {
    NfcApp* nfc = context;
    view_dispatcher_send_custom_event(nfc->view_dispatcher, index);
}

static void cu_popup(NfcApp* nfc, const char* header, const char* text) {
    Popup* popup = nfc->popup;
    popup_reset(popup);
    popup_set_header(popup, header, 64, 24, AlignCenter, AlignCenter);
    popup_set_text(popup, text, 64, 40, AlignCenter, AlignCenter);
    view_dispatcher_switch_to_view(nfc->view_dispatcher, NfcViewPopup);
}

// Command with request body expecting STATUS_SUCCESS.
static bool cu_do(NfcApp* nfc, uint16_t cmd, const uint8_t* req, uint16_t len) {
    uint16_t st = 0;
    return chameleon_ble_exchange(nfc->chameleon, cmd, req, len, &st, NULL, 0, NULL, 2500) &&
           st == CU_STATUS_SUCCESS;
}

static void nfc_scene_chameleon_read_mode_menu(NfcApp* nfc) {
    Submenu* submenu = nfc->submenu;
    submenu_reset(submenu);
    submenu_set_header(submenu, "Read into slot");
    submenu_add_item(
        submenu, "LF: EM410x", ChameleonReadMenuLf, nfc_scene_chameleon_read_cb, nfc);
    submenu_add_item(
        submenu, "HF: 14443-A UID", ChameleonReadMenuHf, nfc_scene_chameleon_read_cb, nfc);
    submenu_add_item(
        submenu, "HF: NTAG UID", ChameleonReadMenuNtag, nfc_scene_chameleon_read_cb, nfc);
    view_dispatcher_switch_to_view(nfc->view_dispatcher, NfcViewMenu);
}

static void nfc_scene_chameleon_read_slot_menu(NfcApp* nfc) {
    Submenu* submenu = nfc->submenu;
    submenu_reset(submenu);
    submenu_set_header(submenu, "Push to which slot?");
    for(uint8_t i = 0; i < 8; i++) {
        char line[16];
        snprintf(line, sizeof(line), "Slot %u", i + 1);
        submenu_add_item(submenu, line, i, nfc_scene_chameleon_read_cb, nfc);
    }
    view_dispatcher_switch_to_view(nfc->view_dispatcher, NfcViewMenu);
}

void nfc_scene_chameleon_read_on_enter(void* context) {
    NfcApp* nfc = context;
    scene_manager_set_scene_state(nfc->scene_manager, NfcSceneChameleonRead, ChameleonReadStatePickMode);
    nfc_scene_chameleon_read_mode_menu(nfc);
}

bool nfc_scene_chameleon_read_on_event(void* context, SceneManagerEvent event) {
    NfcApp* nfc = context;
    bool consumed = false;
    uint32_t state = scene_manager_get_scene_state(nfc->scene_manager, NfcSceneChameleonRead);

    if(event.type != SceneManagerEventTypeCustom) return false;

    if(event.event == ChameleonReadEventScan) {
        uint16_t st = 0, rl = 0;
        bool ok;
        if(nfc->chameleon_read_hf) {
            ok = chameleon_ble_exchange(
                     nfc->chameleon,
                     CU_CMD_HF14A_SCAN,
                     NULL,
                     0,
                     &st,
                     nfc->chameleon_scratch,
                     sizeof(nfc->chameleon_scratch),
                     &rl,
                     3000) &&
                 st == CU_STATUS_HF_TAG_OK && rl >= 4;
        } else {
            uint8_t raw[16];
            ok = chameleon_ble_exchange(
                     nfc->chameleon, CU_CMD_EM410X_SCAN, NULL, 0, &st, raw, sizeof(raw), &rl, 3000) &&
                 st == CU_STATUS_LF_TAG_OK && rl >= 7; // tagtype[2]+id[5]
            if(ok) {
                memcpy(nfc->chameleon_scratch, &raw[2], 5); // EM id only
                rl = 5;
            }
        }
        nfc->chameleon_scratch_len = ok ? rl : 0;
        if(ok) {
            scene_manager_set_scene_state(
                nfc->scene_manager, NfcSceneChameleonRead, ChameleonReadStatePickSlot);
            nfc_scene_chameleon_read_slot_menu(nfc);
        } else {
            cu_popup(nfc, "No tag found", "Place tag on CU,\nBack to retry");
        }
        return true;
    }

    if(event.event == ChameleonReadEventPush) {
        uint8_t slot = nfc->chameleon_selected;
        bool ok;
        if(nfc->chameleon_read_hf) {
            uint16_t hf_type = nfc->chameleon_hf_type ? nfc->chameleon_hf_type :
                                                         CU_TAG_TYPE_MIFARE_1024;
            uint8_t tt[3] = {slot, (hf_type >> 8) & 0xFF, hf_type & 0xFF};
            uint8_t en[3] = {slot, CU_TAG_SENSE_HF, 1};
            ok = cu_do(nfc, CU_CMD_SET_ACTIVE_SLOT, &slot, 1) &&
                 cu_do(nfc, CU_CMD_SET_SLOT_TAG_TYPE, tt, 3) &&
                 cu_do(nfc, CU_CMD_SET_SLOT_ENABLE, en, 3) &&
                 cu_do(
                     nfc,
                     CU_CMD_HF14A_SET_ANTI_COLL_DATA,
                     nfc->chameleon_scratch,
                     nfc->chameleon_scratch_len) &&
                 cu_do(nfc, CU_CMD_SLOT_DATA_CONFIG_SAVE, NULL, 0);
        } else {
            uint8_t tt[3] = {slot, (CU_TAG_TYPE_EM410X >> 8) & 0xFF, CU_TAG_TYPE_EM410X & 0xFF};
            uint8_t en[3] = {slot, CU_TAG_SENSE_LF, 1};
            ok = cu_do(nfc, CU_CMD_SET_ACTIVE_SLOT, &slot, 1) &&
                 cu_do(nfc, CU_CMD_SET_SLOT_TAG_TYPE, tt, 3) &&
                 cu_do(nfc, CU_CMD_SET_SLOT_ENABLE, en, 3) &&
                 cu_do(nfc, CU_CMD_EM410X_SET_EMU_ID, nfc->chameleon_scratch, 5) &&
                 cu_do(nfc, CU_CMD_SLOT_DATA_CONFIG_SAVE, NULL, 0);
        }
        if(ok) {
            char msg[32];
            snprintf(msg, sizeof(msg), "Pushed to slot %u", slot + 1);
            cu_popup(nfc, msg, "Arm it to emulate");
        } else {
            cu_popup(nfc, "Push failed", "Back to retry");
        }
        return true;
    }

    if(state == ChameleonReadStatePickMode) {
        if(event.event == ChameleonReadMenuLf || event.event == ChameleonReadMenuHf ||
           event.event == ChameleonReadMenuNtag) {
            nfc->chameleon_read_hf = (event.event != ChameleonReadMenuLf);
            nfc->chameleon_hf_type = (event.event == ChameleonReadMenuNtag) ?
                                         CU_TAG_TYPE_NTAG_215 :
                                         CU_TAG_TYPE_MIFARE_1024;
            cu_popup(nfc, "Reading", nfc->chameleon_read_hf ? "Scanning HF..." : "Scanning LF...");
            view_dispatcher_send_custom_event(nfc->view_dispatcher, ChameleonReadEventScan);
            consumed = true;
        }
    } else if(state == ChameleonReadStatePickSlot) {
        if(event.event < 8) {
            nfc->chameleon_selected = (uint8_t)event.event;
            cu_popup(nfc, "Writing", "Pushing to slot...");
            view_dispatcher_send_custom_event(nfc->view_dispatcher, ChameleonReadEventPush);
            consumed = true;
        }
    }
    return consumed;
}

void nfc_scene_chameleon_read_on_exit(void* context) {
    NfcApp* nfc = context;
    submenu_reset(nfc->submenu);
    popup_reset(nfc->popup);
}
