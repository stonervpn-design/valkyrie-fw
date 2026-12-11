#include "../nfc_app_i.h"
#include "../helpers/chameleon_ble/chameleon_cmd.h"

typedef enum {
    ChameleonStatusEventLoad = 0x2000,
} ChameleonStatusEvent;

// Returns true + fills the first byte(s) of resp for a no-arg query.
static bool cu_get(NfcApp* nfc, uint16_t cmd, uint8_t* resp, uint16_t cap, uint16_t* rl) {
    uint16_t st = 0;
    return chameleon_ble_exchange(nfc->chameleon, cmd, NULL, 0, &st, resp, cap, rl, 2000) &&
           st == CU_STATUS_SUCCESS;
}

static void nfc_scene_chameleon_status_build(NfcApp* nfc) {
    FuriString* s = nfc->text_box_store;
    furi_string_reset(s);
    uint8_t r[8];
    uint16_t rl = 0;

    if(cu_get(nfc, CU_CMD_GET_APP_VERSION, r, sizeof(r), &rl) && rl >= 2) {
        furi_string_cat_printf(s, "FW: v%u.%u\n", r[0], r[1]);
    } else {
        furi_string_cat_printf(s, "FW: ?\n");
    }
    if(cu_get(nfc, CU_CMD_GET_DEVICE_MODEL, r, sizeof(r), &rl) && rl >= 1) {
        const char* m = (r[0] == 0) ? "Ultra" : (r[0] == 1) ? "Lite" : "?";
        furi_string_cat_printf(s, "Model: %s\n", m);
    }
    if(cu_get(nfc, CU_CMD_GET_BATTERY_INFO, r, sizeof(r), &rl) && rl >= 3) {
        uint16_t mv = ((uint16_t)r[0] << 8) | r[1];
        furi_string_cat_printf(s, "Batt: %u%% (%umV)\n", r[2], mv);
    }
    if(cu_get(nfc, CU_CMD_GET_ACTIVE_SLOT, r, sizeof(r), &rl) && rl >= 1) {
        furi_string_cat_printf(s, "Active slot: %u/8\n", r[0] + 1);
    }
    if(cu_get(nfc, CU_CMD_GET_DEVICE_MODE, r, sizeof(r), &rl) && rl >= 1) {
        furi_string_cat_printf(s, "Mode: %s\n", r[0] ? "Reader" : "Emulate");
    }
    if(cu_get(nfc, CU_CMD_GET_BLE_PAIRING_ENABLE, r, sizeof(r), &rl) && rl >= 1) {
        furi_string_cat_printf(s, "BLE pairing: %s\n", r[0] ? "ON (unsupported)" : "off");
    }
}

void nfc_scene_chameleon_status_on_enter(void* context) {
    NfcApp* nfc = context;
    Popup* popup = nfc->popup;
    popup_reset(popup);
    popup_set_header(popup, "Chameleon Ultra", 64, 24, AlignCenter, AlignCenter);
    popup_set_text(popup, "Reading...", 64, 40, AlignCenter, AlignCenter);
    view_dispatcher_switch_to_view(nfc->view_dispatcher, NfcViewPopup);
    view_dispatcher_send_custom_event(nfc->view_dispatcher, ChameleonStatusEventLoad);
}

bool nfc_scene_chameleon_status_on_event(void* context, SceneManagerEvent event) {
    NfcApp* nfc = context;
    bool consumed = false;

    if(event.type == SceneManagerEventTypeCustom && event.event == ChameleonStatusEventLoad) {
        nfc_scene_chameleon_status_build(nfc);
        text_box_reset(nfc->text_box);
        text_box_set_font(nfc->text_box, TextBoxFontText);
        text_box_set_text(nfc->text_box, furi_string_get_cstr(nfc->text_box_store));
        view_dispatcher_switch_to_view(nfc->view_dispatcher, NfcViewTextBox);
        consumed = true;
    }
    return consumed;
}

void nfc_scene_chameleon_status_on_exit(void* context) {
    NfcApp* nfc = context;
    text_box_reset(nfc->text_box);
    popup_reset(nfc->popup);
}
