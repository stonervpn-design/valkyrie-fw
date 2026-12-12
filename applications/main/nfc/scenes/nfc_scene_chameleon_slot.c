#include "../nfc_app_i.h"
#include "../helpers/chameleon_ble/chameleon_cmd.h"
#include <stdio.h>

// Per-slot actions for the slot selected in the Slots scene
// (nfc->chameleon_selected). Activate, enable/disable each sense, rename the
// HF/LF nickname, and persist. Pure CU commands.

typedef enum {
    ChameleonSlotActActivate = 0,
    ChameleonSlotActToggleHf,
    ChameleonSlotActToggleLf,
    ChameleonSlotActRenameHf,
    ChameleonSlotActRenameLf,
    ChameleonSlotActSave,
    ChameleonSlotEventRename = 0x3600, // text-input result; low byte carries sense
} ChameleonSlotEvent;

static void nfc_scene_chameleon_slot_cb(void* context, uint32_t index) {
    NfcApp* nfc = context;
    view_dispatcher_send_custom_event(nfc->view_dispatcher, index);
}

static bool cu_ok(NfcApp* nfc, uint16_t cmd, const uint8_t* req, uint16_t len) {
    uint16_t st = 0, rl = 0;
    return chameleon_ble_exchange(nfc->chameleon, cmd, req, len, &st, NULL, 0, &rl, 2500) &&
           st == CU_STATUS_SUCCESS;
}

static bool
    cu_slot_enabled(NfcApp* nfc, uint8_t slot, bool* hf_en, bool* lf_en) {
    uint8_t en[16];
    uint16_t st = 0, rl = 0;
    if(!(chameleon_ble_exchange(
             nfc->chameleon, CU_CMD_GET_ENABLED_SLOTS, NULL, 0, &st, en, sizeof(en), &rl, 2000) &&
         st == CU_STATUS_SUCCESS && rl >= 16))
        return false;
    *hf_en = en[slot * 2] != 0;
    *lf_en = en[slot * 2 + 1] != 0;
    return true;
}

static void nfc_scene_chameleon_slot_menu(NfcApp* nfc) {
    uint8_t slot = nfc->chameleon_selected;
    bool hf_en = false, lf_en = false;
    bool have = cu_slot_enabled(nfc, slot, &hf_en, &lf_en);

    Submenu* submenu = nfc->submenu;
    submenu_reset(submenu);
    char hdr[20];
    snprintf(hdr, sizeof(hdr), "Slot %u", slot + 1);
    submenu_set_header(submenu, hdr);

    submenu_add_item(submenu, "Activate", ChameleonSlotActActivate, nfc_scene_chameleon_slot_cb, nfc);
    char l1[24], l2[24];
    snprintf(l1, sizeof(l1), "HF: %s", have ? (hf_en ? "ON (disable)" : "OFF (enable)") : "toggle");
    snprintf(l2, sizeof(l2), "LF: %s", have ? (lf_en ? "ON (disable)" : "OFF (enable)") : "toggle");
    submenu_add_item(submenu, l1, ChameleonSlotActToggleHf, nfc_scene_chameleon_slot_cb, nfc);
    submenu_add_item(submenu, l2, ChameleonSlotActToggleLf, nfc_scene_chameleon_slot_cb, nfc);
    submenu_add_item(submenu, "Rename HF", ChameleonSlotActRenameHf, nfc_scene_chameleon_slot_cb, nfc);
    submenu_add_item(submenu, "Rename LF", ChameleonSlotActRenameLf, nfc_scene_chameleon_slot_cb, nfc);
    submenu_add_item(submenu, "Save config", ChameleonSlotActSave, nfc_scene_chameleon_slot_cb, nfc);
    view_dispatcher_switch_to_view(nfc->view_dispatcher, NfcViewMenu);
}

static void nfc_scene_chameleon_slot_rename_done(void* context) {
    NfcApp* nfc = context;
    // sense was stashed in the scene state low byte when the text input opened
    uint32_t sense = scene_manager_get_scene_state(nfc->scene_manager, NfcSceneChameleonSlot);
    view_dispatcher_send_custom_event(
        nfc->view_dispatcher, ChameleonSlotEventRename | (sense & 0xFF));
}

static void nfc_scene_chameleon_slot_open_rename(NfcApp* nfc, uint8_t sense) {
    scene_manager_set_scene_state(nfc->scene_manager, NfcSceneChameleonSlot, sense);
    nfc->text_store[0] = '\0';
    TextInput* text_input = nfc->text_input;
    text_input_reset(text_input);
    text_input_set_header_text(text_input, sense == CU_TAG_SENSE_HF ? "HF slot name" : "LF slot name");
    text_input_set_result_callback(
        text_input, nfc_scene_chameleon_slot_rename_done, nfc, nfc->text_store, 32, true);
    view_dispatcher_switch_to_view(nfc->view_dispatcher, NfcViewTextInput);
}

void nfc_scene_chameleon_slot_on_enter(void* context) {
    NfcApp* nfc = context;
    nfc_scene_chameleon_slot_menu(nfc);
}

bool nfc_scene_chameleon_slot_on_event(void* context, SceneManagerEvent event) {
    NfcApp* nfc = context;
    bool consumed = false;
    uint8_t slot = nfc->chameleon_selected;

    if(event.type == SceneManagerEventTypeCustom) {
        if(event.event == ChameleonSlotActActivate) {
            uint8_t req = slot;
            cu_ok(nfc, CU_CMD_SET_ACTIVE_SLOT, &req, 1);
            cu_ok(nfc, CU_CMD_SLOT_DATA_CONFIG_SAVE, NULL, 0);
            nfc_scene_chameleon_slot_menu(nfc);
            consumed = true;
        } else if(event.event == ChameleonSlotActToggleHf || event.event == ChameleonSlotActToggleLf) {
            bool hf_en = false, lf_en = false;
            cu_slot_enabled(nfc, slot, &hf_en, &lf_en);
            bool is_hf = (event.event == ChameleonSlotActToggleHf);
            uint8_t sense = is_hf ? CU_TAG_SENSE_HF : CU_TAG_SENSE_LF;
            uint8_t enable = is_hf ? (hf_en ? 0 : 1) : (lf_en ? 0 : 1);
            uint8_t req[3] = {slot, sense, enable};
            cu_ok(nfc, CU_CMD_SET_SLOT_ENABLE, req, sizeof(req));
            nfc_scene_chameleon_slot_menu(nfc);
            consumed = true;
        } else if(event.event == ChameleonSlotActRenameHf) {
            nfc_scene_chameleon_slot_open_rename(nfc, CU_TAG_SENSE_HF);
            consumed = true;
        } else if(event.event == ChameleonSlotActRenameLf) {
            nfc_scene_chameleon_slot_open_rename(nfc, CU_TAG_SENSE_LF);
            consumed = true;
        } else if(event.event == ChameleonSlotActSave) {
            cu_ok(nfc, CU_CMD_SLOT_DATA_CONFIG_SAVE, NULL, 0);
            nfc_scene_chameleon_slot_menu(nfc);
            consumed = true;
        } else if((event.event & 0xFF00) == ChameleonSlotEventRename) {
            uint8_t sense = event.event & 0xFF;
            size_t n = strlen(nfc->text_store);
            if(n > 32) n = 32;
            if(n > 0) {
                uint8_t req[2 + 32];
                req[0] = slot;
                req[1] = sense;
                memcpy(&req[2], nfc->text_store, n);
                cu_ok(nfc, CU_CMD_SET_SLOT_TAG_NICK, req, (uint16_t)(2 + n));
                cu_ok(nfc, CU_CMD_SLOT_DATA_CONFIG_SAVE, NULL, 0);
            }
            nfc_scene_chameleon_slot_menu(nfc);
            consumed = true;
        }
    }
    return consumed;
}

void nfc_scene_chameleon_slot_on_exit(void* context) {
    NfcApp* nfc = context;
    submenu_reset(nfc->submenu);
    text_input_reset(nfc->text_input);
}
