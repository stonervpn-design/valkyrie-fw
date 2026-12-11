#include "../nfc_app_i.h"
#include "../helpers/chameleon_ble/chameleon_cmd.h"
#include "../helpers/chameleon_ble/chameleon_keyconvert.h"

// Password-mode Hitag2 read of a Fiat-class fob on the CU antenna, then derive
// the Fiat V1 RKE key (pm3 key -> brev48). Crack / crypto-read / nonce-capture
// paths are deferred to fast-follow; the companion APK carries the full suite.
typedef enum {
    ChameleonHitagEventRead = 0x2300, // byte-input OK -> show popup
    ChameleonHitagEventDo = 0x2301, // do the blocking read + derive
} ChameleonHitagEvent;

static void nfc_scene_chameleon_hitag2_input_cb(void* context) {
    NfcApp* nfc = context;
    view_dispatcher_send_custom_event(nfc->view_dispatcher, ChameleonHitagEventRead);
}

void nfc_scene_chameleon_hitag2_on_enter(void* context) {
    NfcApp* nfc = context;
    memset(nfc->byte_input_store, 0, 4); // default password 00000000
    nfc->chameleon_fiat_key_valid = false;
    ByteInput* bi = nfc->byte_input;
    byte_input_set_header_text(bi, "Reader password (4 bytes)");
    byte_input_set_result_callback(
        bi, nfc_scene_chameleon_hitag2_input_cb, NULL, nfc, nfc->byte_input_store, 4);
    view_dispatcher_switch_to_view(nfc->view_dispatcher, NfcViewByteInput);
}

static void nfc_scene_chameleon_hitag2_do_read(NfcApp* nfc) {
    uint8_t resp[32];
    uint16_t st = 0, rl = 0;
    bool got = chameleon_ble_exchange(
        nfc->chameleon,
        CU_CMD_LF_HITAG2_READ,
        nfc->byte_input_store,
        4,
        &st,
        resp,
        sizeof(resp),
        &rl,
        4000);

    FuriString* s = nfc->text_box_store;
    furi_string_reset(s);

    if(got && st == CU_STATUS_LF_TAG_OK && rl >= 32) {
        memcpy(nfc->chameleon_hitag2_pages, resp, 32);
        uint8_t key6[6], fiat[6];
        chameleon_hitag2_key_from_pages(resp, key6);
        chameleon_hitag2_brev48(key6, fiat);
        memcpy(nfc->chameleon_fiat_key, fiat, 6);
        nfc->chameleon_fiat_key_valid = true;

        furi_string_cat_printf(
            s, "UID %02X%02X%02X%02X\n", resp[0], resp[1], resp[2], resp[3]);
        furi_string_cat_printf(
            s,
            "pm3 key\n%02X%02X%02X%02X%02X%02X\n",
            key6[0], key6[1], key6[2], key6[3], key6[4], key6[5]);
        furi_string_cat_printf(
            s,
            "Fiat key\n%02X%02X%02X%02X%02X%02X\n",
            fiat[0], fiat[1], fiat[2], fiat[3], fiat[4], fiat[5]);
        furi_string_cat_printf(s, "\nUNVERIFIED until\ntested on the car.");
    } else if(got && st == CU_STATUS_LF_TAG_NO_FOUND && rl >= 6) {
        const char* why = (resp[0] == 1) ? "no START_AUTH" :
                          (resp[0] == 2) ? "password rejected" :
                          (resp[0] == 3) ? "page read" :
                                           "?";
        furi_string_cat_printf(s, "No read\nstage %u (%s)\n", resp[0], why);
        furi_string_cat_printf(
            s, "UID %02X%02X%02X%02X\n", resp[2], resp[3], resp[4], resp[5]);
        furi_string_cat_printf(s, "\nWrong password, or\nnot a Hitag2 fob.");
    } else {
        furi_string_cat_printf(s, "No response from CU.\nStatus %04X", st);
    }

    text_box_reset(nfc->text_box);
    text_box_set_font(nfc->text_box, TextBoxFontText);
    text_box_set_text(nfc->text_box, furi_string_get_cstr(s));
    view_dispatcher_switch_to_view(nfc->view_dispatcher, NfcViewTextBox);
}

bool nfc_scene_chameleon_hitag2_on_event(void* context, SceneManagerEvent event) {
    NfcApp* nfc = context;
    bool consumed = false;

    if(event.type == SceneManagerEventTypeCustom) {
        if(event.event == ChameleonHitagEventRead) {
            Popup* popup = nfc->popup;
            popup_reset(popup);
            popup_set_header(popup, "Hitag2", 64, 24, AlignCenter, AlignCenter);
            popup_set_text(popup, "Reading fob...", 64, 40, AlignCenter, AlignCenter);
            view_dispatcher_switch_to_view(nfc->view_dispatcher, NfcViewPopup);
            view_dispatcher_send_custom_event(nfc->view_dispatcher, ChameleonHitagEventDo);
            consumed = true;
        } else if(event.event == ChameleonHitagEventDo) {
            nfc_scene_chameleon_hitag2_do_read(nfc);
            consumed = true;
        }
    }
    return consumed;
}

void nfc_scene_chameleon_hitag2_on_exit(void* context) {
    NfcApp* nfc = context;
    byte_input_set_result_callback(nfc->byte_input, NULL, NULL, NULL, NULL, 0);
    byte_input_set_header_text(nfc->byte_input, "");
    text_box_reset(nfc->text_box);
    popup_reset(nfc->popup);
}
