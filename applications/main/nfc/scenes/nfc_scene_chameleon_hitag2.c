#include "../nfc_app_i.h"
#include "../helpers/chameleon_ble/chameleon_cmd.h"
#include "../helpers/chameleon_ble/chameleon_keyconvert.h"
#include <flipper_format/flipper_format.h>
#include <storage/storage.h>

// Fiat V1 record field layout. Mirrors lib/subghz/protocols/fiat_v1.c
// fiat_v1_fob_record_write() (the Sub-GHz side's shared helper); duplicated here
// as plain strings because the NFC FAP is a separate binary across the SDK ABI
// and cannot link that firmware symbol. Keep the two in sync.
#define CU_FIAT_PRESET   "FuriHalSubGhzPresetOok650Async"
#define CU_FIAT_FREQ     433920000UL
#define CU_FIAT_BIT      102U

// Password-mode Hitag2 read of a Fiat-class fob on the CU antenna, derive the
// Fiat V1 RKE key (pm3 key -> brev48) on-device (no phone), and save a ready-to-
// emulate Fiat V1 .sub via the shared fiat_v1_fob_record_write() helper. Crack /
// crypto-read / nonce-capture paths are deferred to fast-follow (APK full suite).
typedef enum {
    ChameleonHitagEventRead = 0x2300, // byte-input OK -> show popup
    ChameleonHitagEventDo = 0x2301, // do the blocking read + derive
    // GuiButtonType* (small ints) arrive here too for the "Save .sub" button.
} ChameleonHitagEvent;

static void nfc_scene_chameleon_hitag2_input_cb(void* context) {
    NfcApp* nfc = context;
    view_dispatcher_send_custom_event(nfc->view_dispatcher, ChameleonHitagEventRead);
}

static void
    nfc_scene_chameleon_hitag2_widget_cb(GuiButtonType result, InputType type, void* context) {
    NfcApp* nfc = context;
    if(type == InputTypeShort) view_dispatcher_send_custom_event(nfc->view_dispatcher, result);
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

static void cu_popup(NfcApp* nfc, const char* header, const char* text) {
    Popup* popup = nfc->popup;
    popup_reset(popup);
    popup_set_header(popup, header, 64, 22, AlignCenter, AlignCenter);
    popup_set_text(popup, text, 64, 42, AlignCenter, AlignCenter);
    view_dispatcher_switch_to_view(nfc->view_dispatcher, NfcViewPopup);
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

    if(got && st == CU_STATUS_LF_TAG_OK && rl >= 32) {
        memcpy(nfc->chameleon_hitag2_pages, resp, 32);
        uint8_t key6[6], fiat[6];
        chameleon_hitag2_key_from_pages(resp, key6);
        chameleon_hitag2_brev48(key6, fiat);
        memcpy(nfc->chameleon_fiat_key, fiat, 6);
        nfc->chameleon_fiat_key_valid = true;

        FuriString* s = nfc->text_box_store;
        furi_string_reset(s);
        furi_string_cat_printf(
            s,
            "UID %02X%02X%02X%02X\n"
            "Fiat key %02X%02X%02X%02X%02X%02X\n"
            "UNVERIFIED until car test",
            resp[0], resp[1], resp[2], resp[3],
            fiat[0], fiat[1], fiat[2], fiat[3], fiat[4], fiat[5]);

        widget_reset(nfc->widget);
        widget_add_text_box_element(
            nfc->widget, 0, 0, 128, 40, AlignCenter, AlignTop, furi_string_get_cstr(s), true);
        widget_add_button_element(
            nfc->widget,
            GuiButtonTypeCenter,
            "Save .sub",
            nfc_scene_chameleon_hitag2_widget_cb,
            nfc);
        view_dispatcher_switch_to_view(nfc->view_dispatcher, NfcViewWidget);
    } else if(got && st == CU_STATUS_LF_TAG_NO_FOUND && rl >= 6) {
        cu_popup(nfc, "No read", "Wrong password or\nnot a Hitag2 fob");
    } else {
        cu_popup(nfc, "No response", "Check CU connection");
    }
}

static void nfc_scene_chameleon_hitag2_save(NfcApp* nfc) {
    uint8_t* p = nfc->chameleon_hitag2_pages;
    uint32_t uid = ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];

    FuriString* path = furi_string_alloc();
    furi_string_printf(path, "/ext/subghz/CU_Fiat_%08lX.sub", (unsigned long)uid);

    Storage* storage = furi_record_open(RECORD_STORAGE);
    storage_simply_remove(storage, furi_string_get_cstr(path)); // fresh file, no stale tail
    FlipperFormat* fff = flipper_format_file_alloc(storage);
    bool ok = flipper_format_file_open_always(fff, furi_string_get_cstr(path));
    if(ok) {
        // Fresh, transmittable Fiat V1 record; encoder recomputes Hop/Raw from
        // key+epoch so Cnt/epoch start at 0. Button defaults to 0x1 (lock).
        const uint8_t* key = nfc->chameleon_fiat_key;
        flipper_format_write_header_cstr(fff, "Flipper SubGhz Key File", 1);
        uint32_t v32 = CU_FIAT_FREQ;
        flipper_format_write_uint32(fff, "Frequency", &v32, 1);
        flipper_format_write_string_cstr(fff, "Preset", CU_FIAT_PRESET);
        flipper_format_write_string_cstr(fff, "Protocol", "Fiat V1");
        v32 = CU_FIAT_BIT;
        flipper_format_write_uint32(fff, "Bit", &v32, 1);
        uint8_t keygen[8] = {
            (uint8_t)(uid >> 24), (uint8_t)(uid >> 16), (uint8_t)(uid >> 8), (uint8_t)uid, 0, 0, 0, 0};
        flipper_format_write_hex(fff, "Key", keygen, 8);
        v32 = uid;
        flipper_format_write_uint32(fff, "Serial", &v32, 1);
        v32 = 0x1;
        flipper_format_write_uint32(fff, "Btn", &v32, 1);
        v32 = 0;
        flipper_format_write_uint32(fff, "Cnt", &v32, 1);
        flipper_format_write_hex(fff, "Hitag2 Key", key, 6);
        v32 = 0;
        flipper_format_write_uint32(fff, "Hitag2 Epoch", &v32, 1);
    }
    flipper_format_free(fff);
    furi_record_close(RECORD_STORAGE);

    if(ok) {
        FuriString* msg = furi_string_alloc();
        furi_string_printf(msg, "CU_Fiat_%08lX.sub\nin Sub-GHz > Saved", (unsigned long)uid);
        cu_popup(nfc, "Saved", furi_string_get_cstr(msg));
        furi_string_free(msg);
    } else {
        cu_popup(nfc, "Save failed", "SD card?");
    }
    furi_string_free(path);
}

bool nfc_scene_chameleon_hitag2_on_event(void* context, SceneManagerEvent event) {
    NfcApp* nfc = context;
    bool consumed = false;

    if(event.type == SceneManagerEventTypeCustom) {
        if(event.event == ChameleonHitagEventRead) {
            cu_popup(nfc, "Hitag2", "Reading fob...");
            view_dispatcher_send_custom_event(nfc->view_dispatcher, ChameleonHitagEventDo);
            consumed = true;
        } else if(event.event == ChameleonHitagEventDo) {
            nfc_scene_chameleon_hitag2_do_read(nfc);
            consumed = true;
        } else if(event.event == GuiButtonTypeCenter && nfc->chameleon_fiat_key_valid) {
            nfc_scene_chameleon_hitag2_save(nfc);
            consumed = true;
        }
    }
    return consumed;
}

void nfc_scene_chameleon_hitag2_on_exit(void* context) {
    NfcApp* nfc = context;
    byte_input_set_result_callback(nfc->byte_input, NULL, NULL, NULL, NULL, 0);
    byte_input_set_header_text(nfc->byte_input, "");
    widget_reset(nfc->widget);
    popup_reset(nfc->popup);
}
