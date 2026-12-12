#include "../nfc_app_i.h"
#include "../helpers/chameleon_ble/chameleon_cmd.h"
#include <stdio.h>

typedef enum {
    ChameleonSlotsEventLoad = 0x2100,
} ChameleonSlotsEvent;

static void nfc_scene_chameleon_slots_submenu_cb(void* context, uint32_t index) {
    NfcApp* nfc = context;
    view_dispatcher_send_custom_event(nfc->view_dispatcher, index);
}

static bool cu_get(NfcApp* nfc, uint16_t cmd, uint8_t* resp, uint16_t cap, uint16_t* rl) {
    uint16_t st = 0;
    return chameleon_ble_exchange(nfc->chameleon, cmd, NULL, 0, &st, resp, cap, rl, 2000) &&
           st == CU_STATUS_SUCCESS;
}

static void nfc_scene_chameleon_slots_load(NfcApp* nfc) {
    Submenu* submenu = nfc->submenu;
    submenu_reset(submenu);
    submenu_set_header(submenu, "Slots");

    uint8_t info[32]; // [8]{u16 hf BE, u16 lf BE}
    uint8_t en[16]; // [8]{u8 hf, u8 lf}
    uint8_t act[2];
    uint16_t rl = 0;
    bool have_info = cu_get(nfc, CU_CMD_GET_SLOT_INFO, info, sizeof(info), &rl) && rl >= 32;
    bool have_en = cu_get(nfc, CU_CMD_GET_ENABLED_SLOTS, en, sizeof(en), &rl) && rl >= 16;
    uint8_t active = (cu_get(nfc, CU_CMD_GET_ACTIVE_SLOT, act, sizeof(act), &rl) && rl >= 1) ?
                         act[0] :
                         0xFF;

    for(uint8_t i = 0; i < 8; i++) {
        uint16_t hf = have_info ? (((uint16_t)info[i * 4] << 8) | info[i * 4 + 1]) : 0;
        uint16_t lf = have_info ? (((uint16_t)info[i * 4 + 2] << 8) | info[i * 4 + 3]) : 0;
        bool en_hf = have_en && en[i * 2];
        bool en_lf = have_en && en[i * 2 + 1];
        char line[40];
        snprintf(
            line,
            sizeof(line),
            "%u%s HF:%u%s LF:%u%s",
            i + 1,
            (i == active) ? "*" : " ",
            hf,
            en_hf ? "" : "x",
            lf,
            en_lf ? "" : "x");
        submenu_add_item(submenu, line, i, nfc_scene_chameleon_slots_submenu_cb, nfc);
    }
    view_dispatcher_switch_to_view(nfc->view_dispatcher, NfcViewMenu);
}

void nfc_scene_chameleon_slots_on_enter(void* context) {
    NfcApp* nfc = context;
    Popup* popup = nfc->popup;
    popup_reset(popup);
    popup_set_header(popup, "Slots", 64, 24, AlignCenter, AlignCenter);
    popup_set_text(popup, "Reading...", 64, 40, AlignCenter, AlignCenter);
    view_dispatcher_switch_to_view(nfc->view_dispatcher, NfcViewPopup);
    view_dispatcher_send_custom_event(nfc->view_dispatcher, ChameleonSlotsEventLoad);
}

bool nfc_scene_chameleon_slots_on_event(void* context, SceneManagerEvent event) {
    NfcApp* nfc = context;
    bool consumed = false;

    if(event.type == SceneManagerEventTypeCustom) {
        if(event.event == ChameleonSlotsEventLoad) {
            nfc_scene_chameleon_slots_load(nfc);
            consumed = true;
        } else if(event.event < 8) {
            // Remember the slot and open its per-slot action menu.
            nfc->chameleon_selected = (uint8_t)event.event;
            scene_manager_next_scene(nfc->scene_manager, NfcSceneChameleonSlot);
            consumed = true;
        }
    }
    return consumed;
}

void nfc_scene_chameleon_slots_on_exit(void* context) {
    NfcApp* nfc = context;
    submenu_reset(nfc->submenu);
    popup_reset(nfc->popup);
}
