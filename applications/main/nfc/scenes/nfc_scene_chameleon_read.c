#include "../nfc_app_i.h"
#include "../helpers/chameleon_ble/chameleon_cmd.h"
#include "../helpers/chameleon_ble/chameleon_lfrfid_map.h"
#include <flipper_format/flipper_format.h>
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
    ChameleonReadMenuLfFile = 3,
    ChameleonReadEventScan = 0x3000,
    ChameleonReadEventPush = 0x3001,
} ChameleonReadEvent;

// Result of staging a Flipper-read LF file for the slot push (the "clone bus").
typedef enum {
    CloneLoadCancelled = 0, // user backed out of the browser
    CloneLoadOk = 1, // staged in chameleon_scratch, ready for push
    CloneLoadUnsupported = 2, // file opened but its protocol has no CU emulator
} CloneLoadResult;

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

// LF tag-type -> short name + matching emulator-load command.
static const char* cu_lf_type_name(uint16_t t) {
    switch(t) {
    case CU_TAG_TYPE_EM410X: return "EM410x";
    case CU_TAG_TYPE_FDXB: return "FDX-B";
    case CU_TAG_TYPE_PAC: return "PAC/Stanley";
    case CU_TAG_TYPE_VIKING: return "Viking";
    case CU_TAG_TYPE_JABLOTRON: return "Jablotron";
    case CU_TAG_TYPE_HID_PROX: return "HID Prox";
    case CU_TAG_TYPE_IOPROX: return "ioProx";
    case CU_TAG_TYPE_INDALA: return "Indala";
    default: return "LF tag";
    }
}

static uint16_t cu_lf_set_emu_cmd(uint16_t t) {
    switch(t) {
    case CU_TAG_TYPE_EM410X: return CU_CMD_EM410X_SET_EMU_ID;
    case CU_TAG_TYPE_FDXB: return CU_CMD_FDXB_SET_EMU_ID;
    case CU_TAG_TYPE_PAC: return CU_CMD_PAC_SET_EMU_ID;
    case CU_TAG_TYPE_VIKING: return CU_CMD_VIKING_SET_EMU_ID;
    case CU_TAG_TYPE_JABLOTRON: return CU_CMD_JABLOTRON_SET_EMU_ID;
    case CU_TAG_TYPE_HID_PROX: return CU_CMD_HIDPROX_SET_EMU_ID;
    case CU_TAG_TYPE_IOPROX: return CU_CMD_IOPROX_SET_EMU_ID;
    case CU_TAG_TYPE_INDALA: return CU_CMD_INDALA_SET_EMU_ID;
    default: return 0;
    }
}

static void nfc_scene_chameleon_read_mode_menu(NfcApp* nfc) {
    Submenu* submenu = nfc->submenu;
    submenu_reset(submenu);
    submenu_set_header(submenu, "Read into slot");
    submenu_add_item(
        submenu, "LF: auto-detect", ChameleonReadMenuLf, nfc_scene_chameleon_read_cb, nfc);
    submenu_add_item(
        submenu, "HF: 14443-A UID", ChameleonReadMenuHf, nfc_scene_chameleon_read_cb, nfc);
    submenu_add_item(
        submenu, "HF: NTAG UID", ChameleonReadMenuNtag, nfc_scene_chameleon_read_cb, nfc);
    submenu_add_item(
        submenu,
        "LF file -> CU (Flipper read)",
        ChameleonReadMenuLfFile,
        nfc_scene_chameleon_read_cb,
        nfc);
    view_dispatcher_switch_to_view(nfc->view_dispatcher, NfcViewMenu);
}

static void nfc_scene_chameleon_read_slot_menu(NfcApp* nfc) {
    Submenu* submenu = nfc->submenu;
    submenu_reset(submenu);
    char hdr[32];
    if(nfc->chameleon_read_hf) {
        snprintf(hdr, sizeof(hdr), "14443-A -> slot?");
    } else {
        snprintf(hdr, sizeof(hdr), "%s -> slot?", cu_lf_type_name(nfc->chameleon_hf_type));
    }
    submenu_set_header(submenu, hdr);
    for(uint8_t i = 0; i < 8; i++) {
        char line[16];
        snprintf(line, sizeof(line), "Slot %u", i + 1);
        submenu_add_item(submenu, line, i, nfc_scene_chameleon_read_cb, nfc);
    }
    view_dispatcher_switch_to_view(nfc->view_dispatcher, NfcViewMenu);
}

// Clone bus: stage a tag the Flipper read on its OWN front-end (a saved .rfid)
// for the slot push, instead of scanning on the CU. This lets LF tags the CU
// reader cannot decode (e.g. an EM4100 whose bit timing the CU front-end can't
// lock onto) still become CU emulation slots. The staged bytes flow through the
// exact same ChameleonReadEventPush path as a CU-side read.
static CloneLoadResult nfc_scene_chameleon_read_load_lfrfid(NfcApp* nfc) {
    DialogsFileBrowserOptions opts;
    dialog_file_browser_set_basic_options(&opts, ".rfid", NULL);
    opts.base_path = EXT_PATH("lfrfid");
    opts.hide_dot_files = true;

    FuriString* path = furi_string_alloc_set(EXT_PATH("lfrfid"));
    FuriString* key_type = furi_string_alloc();
    FlipperFormat* ff = flipper_format_file_alloc(nfc->storage);
    CloneLoadResult result = CloneLoadCancelled;

    if(dialog_file_browser_show(nfc->dialogs, path, path, &opts)) {
        result = CloneLoadUnsupported; // a file was chosen; downgrade only on success
        do {
            if(!flipper_format_file_open_existing(ff, furi_string_get_cstr(path))) break;
            if(!flipper_format_read_string(ff, "Key type", key_type)) break;
            size_t need = 0;
            uint16_t cu_type = chameleon_lfrfid_cu_type(furi_string_get_cstr(key_type), &need);
            if(cu_type == 0 || need == 0 || need > sizeof(nfc->chameleon_scratch)) break;
            if(!flipper_format_read_hex(ff, "Data", nfc->chameleon_scratch, (uint16_t)need)) break;
            nfc->chameleon_scratch_len = (uint16_t)need;
            nfc->chameleon_hf_type = cu_type;
            nfc->chameleon_read_hf = false;
            result = CloneLoadOk;
        } while(0);
    }

    flipper_format_free(ff);
    furi_string_free(key_type);
    furi_string_free(path);
    return result;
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
        // The CU boots in tag/emulate mode (and Arm/Hitag2 leave it emulating);
        // reader scans return nothing unless we switch it to reader mode first.
        // Verify the switch actually took (retry once -- the first switch right
        // after emulation can be dropped), then let the reader field power up
        // before scanning, or the scan races an un-powered front-end and the CU
        // returns no tag even though one is present.
        uint8_t reader = 1;
        if(!cu_do(nfc, CU_CMD_CHANGE_DEVICE_MODE, &reader, 1)) {
            furi_delay_ms(100);
            cu_do(nfc, CU_CMD_CHANGE_DEVICE_MODE, &reader, 1);
        }
        furi_delay_ms(200);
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
            // EM410x is by far the most common LF tag; its dedicated reader has a
            // full read window, whereas LF_SEARCH gives each protocol only a short
            // slice and can miss EM410x. So try EM410X_SCAN first, then fall back
            // to the full sweep (HID/ioProx/PAC/Viking/Jablotron/FDX-B/Indala...).
            // Both reply tagtype[2 BE]|id.
            uint8_t raw[24];
            ok = chameleon_ble_exchange(
                     nfc->chameleon, CU_CMD_EM410X_SCAN, NULL, 0, &st, raw, sizeof(raw), &rl, 3000) &&
                 st == CU_STATUS_LF_TAG_OK && rl >= 7;
            if(ok) {
                nfc->chameleon_hf_type = CU_TAG_TYPE_EM410X;
                memcpy(nfc->chameleon_scratch, &raw[2], 5);
                rl = 5;
            } else {
                ok = chameleon_ble_exchange(
                         nfc->chameleon, CU_CMD_LF_SEARCH, NULL, 0, &st, raw, sizeof(raw), &rl,
                         6000) &&
                     st == CU_STATUS_LF_TAG_OK && rl >= 3;
                if(ok) {
                    // Reuse chameleon_hf_type to carry the detected LF type for push.
                    nfc->chameleon_hf_type = ((uint16_t)raw[0] << 8) | raw[1];
                    uint16_t idlen = rl - 2;
                    if(idlen > sizeof(nfc->chameleon_scratch))
                        idlen = sizeof(nfc->chameleon_scratch);
                    memcpy(nfc->chameleon_scratch, &raw[2], idlen);
                    rl = idlen;
                }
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
            uint16_t lf_type = nfc->chameleon_hf_type ? nfc->chameleon_hf_type :
                                                         CU_TAG_TYPE_EM410X;
            uint16_t emu_cmd = cu_lf_set_emu_cmd(lf_type);
            uint8_t tt[3] = {slot, (lf_type >> 8) & 0xFF, lf_type & 0xFF};
            uint8_t en[3] = {slot, CU_TAG_SENSE_LF, 1};
            ok = emu_cmd != 0 && cu_do(nfc, CU_CMD_SET_ACTIVE_SLOT, &slot, 1) &&
                 cu_do(nfc, CU_CMD_SET_SLOT_TAG_TYPE, tt, 3) &&
                 cu_do(nfc, CU_CMD_SET_SLOT_ENABLE, en, 3) &&
                 cu_do(nfc, emu_cmd, nfc->chameleon_scratch, nfc->chameleon_scratch_len) &&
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
        } else if(event.event == ChameleonReadMenuLfFile) {
            consumed = true;
            CloneLoadResult r = nfc_scene_chameleon_read_load_lfrfid(nfc);
            if(r == CloneLoadOk) {
                scene_manager_set_scene_state(
                    nfc->scene_manager, NfcSceneChameleonRead, ChameleonReadStatePickSlot);
                nfc_scene_chameleon_read_slot_menu(nfc);
            } else if(r == CloneLoadUnsupported) {
                cu_popup(nfc, "Can't clone that", "Pick an LF type the\nCU emulates (EM4100)");
            } else {
                // Cancelled: redraw the mode menu so the scene stays usable.
                nfc_scene_chameleon_read_mode_menu(nfc);
            }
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
