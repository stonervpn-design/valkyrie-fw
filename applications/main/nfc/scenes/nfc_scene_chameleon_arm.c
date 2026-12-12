#include "../nfc_app_i.h"
#include "../helpers/chameleon_ble/chameleon_cmd.h"
#include <stdio.h>

typedef enum {
    ChameleonArmEventLoad = 0x2200,
    ChameleonArmEventDo = 0x2201,
} ChameleonArmEvent;

static void nfc_scene_chameleon_arm_submenu_cb(void* context, uint32_t index) {
    NfcApp* nfc = context;
    view_dispatcher_send_custom_event(nfc->view_dispatcher, index);
}

static bool cu_get(NfcApp* nfc, uint16_t cmd, uint8_t* resp, uint16_t cap, uint16_t* rl) {
    uint16_t st = 0;
    return chameleon_ble_exchange(nfc->chameleon, cmd, NULL, 0, &st, resp, cap, rl, 2000) &&
           st == CU_STATUS_SUCCESS;
}

static void nfc_scene_chameleon_arm_list(NfcApp* nfc) {
    Submenu* submenu = nfc->submenu;
    submenu_reset(submenu);
    submenu_set_header(submenu, "Arm which slot?");

    uint8_t info[32];
    uint8_t act[2];
    uint16_t rl = 0;
    bool have_info = cu_get(nfc, CU_CMD_GET_SLOT_INFO, info, sizeof(info), &rl) && rl >= 32;
    uint8_t active = (cu_get(nfc, CU_CMD_GET_ACTIVE_SLOT, act, sizeof(act), &rl) && rl >= 1) ?
                         act[0] :
                         0xFF;

    for(uint8_t i = 0; i < 8; i++) {
        uint16_t hf = have_info ? (((uint16_t)info[i * 4] << 8) | info[i * 4 + 1]) : 0;
        uint16_t lf = have_info ? (((uint16_t)info[i * 4 + 2] << 8) | info[i * 4 + 3]) : 0;
        char line[40];
        snprintf(
            line, sizeof(line), "%u%s HF:%u LF:%u", i + 1, (i == active) ? "*" : " ", hf, lf);
        submenu_add_item(submenu, line, i, nfc_scene_chameleon_arm_submenu_cb, nfc);
    }
    view_dispatcher_switch_to_view(nfc->view_dispatcher, NfcViewMenu);
}

void nfc_scene_chameleon_arm_on_enter(void* context) {
    NfcApp* nfc = context;
    Popup* popup = nfc->popup;
    popup_reset(popup);
    popup_set_header(popup, "Arm Emulation", 64, 24, AlignCenter, AlignCenter);
    popup_set_text(popup, "Reading...", 64, 40, AlignCenter, AlignCenter);
    view_dispatcher_switch_to_view(nfc->view_dispatcher, NfcViewPopup);
    view_dispatcher_send_custom_event(nfc->view_dispatcher, ChameleonArmEventLoad);
}

bool nfc_scene_chameleon_arm_on_event(void* context, SceneManagerEvent event) {
    NfcApp* nfc = context;
    bool consumed = false;

    if(event.type == SceneManagerEventTypeCustom) {
        if(event.event == ChameleonArmEventLoad) {
            nfc_scene_chameleon_arm_list(nfc);
            consumed = true;
        } else if(event.event == ChameleonArmEventDo) {
            uint8_t slot = nfc->chameleon_selected;
            uint8_t emulate = 0; // 0 = tag/emulation mode

            // Run each step individually so a failure names the exact command
            // and surfaces the CU status code, instead of a blind "Arm failed".
            const char* step = NULL;
            uint16_t st = 0;

            if(!chameleon_ble_exchange(
                   nfc->chameleon, CU_CMD_SET_ACTIVE_SLOT, &slot, 1, &st, NULL, 0, NULL, 2000) ||
               st != CU_STATUS_SUCCESS) {
                step = "SetSlot";
            } else if(
                !chameleon_ble_exchange(
                    nfc->chameleon, CU_CMD_CHANGE_DEVICE_MODE, &emulate, 1, &st, NULL, 0, NULL, 2000) ||
                st != CU_STATUS_SUCCESS) {
                step = "Mode";
            } else if(
                !chameleon_ble_exchange(
                    nfc->chameleon, CU_CMD_SLOT_DATA_CONFIG_SAVE, NULL, 0, &st, NULL, 0, NULL, 2000) ||
                st != CU_STATUS_SUCCESS) {
                step = "Save";
            }

            Popup* popup = nfc->popup;
            popup_reset(popup);
            if(step == NULL) {
                char msg[32];
                snprintf(msg, sizeof(msg), "Slot %u armed", slot + 1);
                popup_set_header(popup, msg, 64, 24, AlignCenter, AlignCenter);
                popup_set_text(popup, "Emulating. Back to menu", 64, 40, AlignCenter, AlignCenter);
            } else {
                char hdr[40];
                snprintf(hdr, sizeof(hdr), "Arm failed: %s", step);
                char sub[40];
                snprintf(sub, sizeof(sub), "CU status 0x%04X", st);
                popup_set_header(popup, hdr, 64, 22, AlignCenter, AlignCenter);
                popup_set_text(popup, sub, 64, 40, AlignCenter, AlignCenter);
            }
            view_dispatcher_switch_to_view(nfc->view_dispatcher, NfcViewPopup);
            consumed = true;
        } else if(event.event < 8) {
            nfc->chameleon_selected = (uint8_t)event.event;
            Popup* popup = nfc->popup;
            popup_reset(popup);
            popup_set_header(popup, "Arm Emulation", 64, 24, AlignCenter, AlignCenter);
            popup_set_text(popup, "Arming...", 64, 40, AlignCenter, AlignCenter);
            view_dispatcher_switch_to_view(nfc->view_dispatcher, NfcViewPopup);
            view_dispatcher_send_custom_event(nfc->view_dispatcher, ChameleonArmEventDo);
            consumed = true;
        }
    }
    return consumed;
}

void nfc_scene_chameleon_arm_on_exit(void* context) {
    NfcApp* nfc = context;
    submenu_reset(nfc->submenu);
    popup_reset(nfc->popup);
}
