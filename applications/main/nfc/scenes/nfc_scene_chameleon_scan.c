#include "../nfc_app_i.h"
#include <furi_ble/central.h>
#include <string.h>

// Private custom events (kept well above submenu device indices 0..15).
typedef enum {
    ChameleonScanEventStart = 0x1000,
    ChameleonScanEventConnect = 0x1001,
} ChameleonScanEvent;

#define AD_TYPE_NAME_SHORT    0x08
#define AD_TYPE_NAME_COMPLETE 0x09
#define CHAMELEON_SCAN_MS     6000
#define CHAMELEON_CONNECT_MS  5000

// Advertising report callback. Runs on the BLE event thread: keep it short and
// do not call central APIs. Matches by advertised name containing "hameleon"
// (the device advertises "ChameleonUltra"). Only writer of the device array;
// the UI thread reads it after ble_central_scan_stop(), which is the barrier.
static void nfc_scene_chameleon_scan_cb(const BleCentralAdvReport* report, void* context) {
    NfcApp* nfc = context;
    if(nfc->chameleon_device_count >= NFC_CHAMELEON_MAX_DEVICES) return;

    const uint8_t* name = NULL;
    uint8_t nlen = 0;
    if(!ble_central_adv_find(report, AD_TYPE_NAME_COMPLETE, &name, &nlen) &&
       !ble_central_adv_find(report, AD_TYPE_NAME_SHORT, &name, &nlen)) {
        return;
    }

    bool match = false;
    if(nlen >= 8) {
        for(uint8_t i = 0; (uint8_t)(i + 8) <= nlen; i++) {
            if(memcmp(&name[i], "hameleon", 8) == 0) {
                match = true;
                break;
            }
        }
    }
    if(!match) return;

    // Dedupe by address.
    for(uint8_t i = 0; i < nfc->chameleon_device_count; i++) {
        if(memcmp(nfc->chameleon_devices[i].addr, report->addr, 6) == 0) return;
    }

    NfcChameleonDevice* d = &nfc->chameleon_devices[nfc->chameleon_device_count];
    memcpy(d->addr, report->addr, 6);
    d->addr_type = report->addr_type;
    d->rssi = report->rssi;
    uint8_t copy = nlen < (NFC_CHAMELEON_NAME_SIZE - 1) ? nlen : (NFC_CHAMELEON_NAME_SIZE - 1);
    memcpy(d->name, name, copy);
    d->name[copy] = '\0';
    nfc->chameleon_device_count++;
}

static void nfc_scene_chameleon_scan_submenu_cb(void* context, uint32_t index) {
    NfcApp* nfc = context;
    view_dispatcher_send_custom_event(nfc->view_dispatcher, index);
}

static void nfc_scene_chameleon_scan_popup(NfcApp* nfc, const char* header, const char* text) {
    Popup* popup = nfc->popup;
    popup_reset(popup);
    popup_set_header(popup, header, 64, 12, AlignCenter, AlignTop);
    popup_set_text(popup, text, 64, 34, AlignCenter, AlignTop);
    view_dispatcher_switch_to_view(nfc->view_dispatcher, NfcViewPopup);
}

void nfc_scene_chameleon_scan_on_enter(void* context) {
    NfcApp* nfc = context;

    if(!furi_hal_bt_is_central_supported()) {
        nfc_scene_chameleon_scan_popup(
            nfc, "Full BLE stack needed", "Flash valkyrie-\nfullble-stack.tgz first");
        return;
    }

    // Allocate the central role before any ble_central_* call. scan_start/connect
    // furi_check(ble_central), so skipping this crashes the firmware. Idempotent.
    ble_central_init();

    // No furi_hal_bt_is_advertising() in this HAL: stop unconditionally and let
    // Start's flow-cleanup restore it (the NFC app advertises by default).
    if(!nfc->chameleon_adv_suspended) {
        furi_hal_bt_stop_advertising();
        nfc->chameleon_adv_suspended = true;
    }

    nfc->chameleon_device_count = 0;
    nfc_scene_chameleon_scan_popup(nfc, "Chameleon Ultra", "Scanning...");
    view_dispatcher_send_custom_event(nfc->view_dispatcher, ChameleonScanEventStart);
}

bool nfc_scene_chameleon_scan_on_event(void* context, SceneManagerEvent event) {
    NfcApp* nfc = context;
    bool consumed = false;

    if(event.type == SceneManagerEventTypeCustom) {
        if(event.event == ChameleonScanEventStart) {
            ble_central_scan_start(nfc_scene_chameleon_scan_cb, nfc);
            furi_delay_ms(CHAMELEON_SCAN_MS);
            ble_central_scan_stop();

            if(nfc->chameleon_device_count == 0) {
                nfc_scene_chameleon_scan_popup(
                    nfc, "No Chameleon found", "Power it on,\nBack to retry");
            } else {
                Submenu* submenu = nfc->submenu;
                submenu_reset(submenu);
                submenu_set_header(submenu, "Select Chameleon");
                for(uint8_t i = 0; i < nfc->chameleon_device_count; i++) {
                    submenu_add_item(
                        submenu,
                        nfc->chameleon_devices[i].name,
                        i,
                        nfc_scene_chameleon_scan_submenu_cb,
                        nfc);
                }
                view_dispatcher_switch_to_view(nfc->view_dispatcher, NfcViewMenu);
            }
            consumed = true;
        } else if(event.event == ChameleonScanEventConnect) {
            NfcChameleonDevice* d = &nfc->chameleon_devices[nfc->chameleon_selected];
            bool ok = chameleon_ble_connect(
                nfc->chameleon, d->addr, d->addr_type, CHAMELEON_CONNECT_MS);
            if(ok) {
                scene_manager_next_scene(nfc->scene_manager, NfcSceneChameleonMenu);
            } else {
                nfc_scene_chameleon_scan_popup(
                    nfc, "Connection failed", "Back to retry");
            }
            consumed = true;
        } else if(event.event < NFC_CHAMELEON_MAX_DEVICES) {
            nfc->chameleon_selected = (uint8_t)event.event;
            nfc_scene_chameleon_scan_popup(nfc, "Chameleon Ultra", "Connecting...");
            view_dispatcher_send_custom_event(nfc->view_dispatcher, ChameleonScanEventConnect);
            consumed = true;
        }
    }

    return consumed;
}

void nfc_scene_chameleon_scan_on_exit(void* context) {
    NfcApp* nfc = context;
    ble_central_scan_stop();
    submenu_reset(nfc->submenu);
    popup_reset(nfc->popup);
}
