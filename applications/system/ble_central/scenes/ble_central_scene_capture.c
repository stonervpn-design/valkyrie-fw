#include "../ble_central_app_i.h"
#include "engine/bce_capture.h"
#include <furi_hal_rtc.h>
#include <stdio.h>

#define BCE_CAPTURE_DIR EXT_PATH("apps_data/ble_central")

static void write_sidecar(BleCentralApp* app, const BceDevice* d, const char* path) {
    File* f = storage_file_alloc(app->storage);
    if(storage_file_open(f, path, FSAM_WRITE, FSOM_CREATE_ALWAYS)) {
        char line[96];
        for(size_t si = 0; si < bce_device_service_count(d); si++) {
            BceService* s = bce_device_service_at(d, si);
            for(size_t ci = 0; ci < bce_service_char_count(s); ci++) {
                BceCharacteristic* c = bce_service_char_at(s, ci);
                uint8_t vlen = 0;
                const uint8_t* v = bce_char_value(c, &vlen);
                int n = snprintf(
                    line, sizeof(line), "%04X,%02X,", bce_char_value_handle(c), bce_char_props(c));
                storage_file_write(f, line, n);
                for(uint8_t b = 0; b < vlen && b < 32; b++) {
                    n = snprintf(line, sizeof(line), "%02X", v[b]);
                    storage_file_write(f, line, n);
                }
                storage_file_write(f, "\n", 1);
            }
        }
        storage_file_close(f);
    }
    storage_file_free(f);
}

void ble_central_scene_capture_on_enter(void* context) {
    BleCentralApp* app = context;
    widget_reset(app->widget);

    const BceDevice* d = bce_engine_device(app->engine);
    bool ok = false;
    char path[128];
    if(d) {
        storage_common_mkdir(app->storage, BCE_CAPTURE_DIR);
        const uint8_t* a = bce_device_addr(d);
        uint32_t ts = furi_hal_rtc_get_timestamp();
        snprintf(
            path, sizeof(path), "%s/%02X%02X%02X%02X%02X%02X-%lu.txt", BCE_CAPTURE_DIR,
            a[0], a[1], a[2], a[3], a[4], a[5], (unsigned long)ts);

        char* buf = malloc(4096);
        size_t len = bce_capture_format(d, app->sel_profile_name, buf, 4096);
        File* f = storage_file_alloc(app->storage);
        if(storage_file_open(f, path, FSAM_WRITE, FSOM_CREATE_ALWAYS)) {
            storage_file_write(f, buf, len);
            storage_file_close(f);
            ok = true;
        }
        storage_file_free(f);
        free(buf);

        char sidecar[128];
        snprintf(
            sidecar, sizeof(sidecar), "%s/%02X%02X%02X%02X%02X%02X-%lu.gatt", BCE_CAPTURE_DIR,
            a[0], a[1], a[2], a[3], a[4], a[5], (unsigned long)ts);
        write_sidecar(app, d, sidecar);
    }

    widget_add_string_element(
        app->widget, 64, 6, AlignCenter, AlignTop, FontPrimary, ok ? "Captured" : "Capture failed");
    if(ok) {
        widget_add_string_multiline_element(
            app->widget, 0, 22, AlignLeft, AlignTop, FontSecondary, path);
    }
    view_dispatcher_switch_to_view(app->view_dispatcher, BceViewWidget);
}

bool ble_central_scene_capture_on_event(void* context, SceneManagerEvent event) {
    UNUSED(context);
    UNUSED(event);
    return false;
}

void ble_central_scene_capture_on_exit(void* context) {
    BleCentralApp* app = context;
    widget_reset(app->widget);
}
