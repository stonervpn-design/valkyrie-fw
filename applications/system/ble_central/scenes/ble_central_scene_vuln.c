#include "../ble_central_app_i.h"
#include "engine/bce_vulnscan.h"
#include <furi_hal_rtc.h>
#include <stdio.h>
#include <string.h>

#define BCE_VULN_DIR EXT_PATH("apps_data/ble_central")

#define VULN_VIEW 1

/* scene_state */
#define ST_LOADING 0
#define ST_HUB     1
#define ST_REPORT  2

#define VULN_MAX 32

static char sev_letter(BceVulnSeverity s) {
    switch(s) {
    case BceVulnHigh: return 'H';
    case BceVulnMed: return 'M';
    case BceVulnLow: return 'L';
    default: return 'i';
    }
}

/* Runs the analyzer over the current tree, formats a ranked report into
 * text_box_store, and returns the finding count. */
static size_t vuln_render(BleCentralApp* app) {
    const BceDevice* d = bce_engine_device(app->engine);
    BceLinkFacts lf = {
        .addr_type = app->sel_addr_type,
        .has_name = app->sel_profile_name != NULL,
        .has_appearance = false,
    };
    BceVulnFinding* f = malloc(sizeof(BceVulnFinding) * VULN_MAX);
    size_t n = d ? bce_vulnscan_run(d, lf, f, VULN_MAX) : 0;

    furi_string_reset(app->text_box_store);
    const uint8_t* a = d ? bce_device_addr(d) : app->sel_addr;
    furi_string_cat_printf(
        app->text_box_store,
        "Vuln Hunt %02X%02X%02X%02X%02X%02X\n%u findings\n\n",
        a[0], a[1], a[2], a[3], a[4], a[5], (unsigned)n);
    for(size_t i = 0; i < n; i++) {
        if(f[i].handle)
            furi_string_cat_printf(
                app->text_box_store, "[%c] %04X %s\n", sev_letter(f[i].sev), f[i].handle, f[i].text);
        else
            furi_string_cat_printf(
                app->text_box_store, "[%c] %s\n", sev_letter(f[i].sev), f[i].text);
    }
    free(f);
    return n;
}

static void vuln_save(BleCentralApp* app) {
    const BceDevice* d = bce_engine_device(app->engine);
    if(!d) return;
    storage_common_mkdir(app->storage, BCE_VULN_DIR);
    const uint8_t* a = bce_device_addr(d);
    uint32_t ts = furi_hal_rtc_get_timestamp();
    char path[128];
    snprintf(
        path, sizeof(path), "%s/%02X%02X%02X%02X%02X%02X-%lu.vuln.txt", BCE_VULN_DIR,
        a[0], a[1], a[2], a[3], a[4], a[5], (unsigned long)ts);
    File* file = storage_file_alloc(app->storage);
    if(storage_file_open(file, path, FSAM_WRITE, FSOM_CREATE_ALWAYS)) {
        const char* s = furi_string_get_cstr(app->text_box_store);
        storage_file_write(file, s, strlen(s));
        storage_file_close(file);
    }
    storage_file_free(file);
}

static void vuln_item_cb(void* context, uint32_t index) {
    BleCentralApp* app = context;
    view_dispatcher_send_custom_event(app->view_dispatcher, index);
}

static void vuln_build_hub(BleCentralApp* app, size_t count) {
    submenu_reset(app->submenu);
    char header[32];
    snprintf(header, sizeof(header), "Vuln: %u findings", (unsigned)count);
    submenu_set_header(app->submenu, header);
    submenu_add_item(app->submenu, "View findings", VULN_VIEW, vuln_item_cb, app);
    app->char_subview = ST_HUB; /* reuse the generic subview field */
}

void ble_central_scene_vuln_on_enter(void* context) {
    BleCentralApp* app = context;
    app->char_subview = ST_LOADING;
    view_dispatcher_switch_to_view(app->view_dispatcher, BceViewLoading);
    bce_engine_vuln_read_all(app->engine);
}

bool ble_central_scene_vuln_on_event(void* context, SceneManagerEvent event) {
    BleCentralApp* app = context;

    if(event.type == SceneManagerEventTypeBack) {
        if(app->char_subview == ST_REPORT) {
            vuln_build_hub(app, scene_manager_get_scene_state(app->scene_manager, BceSceneVuln));
            view_dispatcher_switch_to_view(app->view_dispatcher, BceViewSubmenu);
            return true;
        }
        return false; /* hub or loading -> pop to device */
    }

    if(event.type == SceneManagerEventTypeCustom) {
        if(event.event >= BCE_ENGINE_EVENT_BASE) {
            BceEngineEvent evt = (BceEngineEvent)(event.event - BCE_ENGINE_EVENT_BASE);
            if(evt == BceEvtVulnReadDone) {
                size_t n = vuln_render(app);
                vuln_save(app);
                scene_manager_set_scene_state(app->scene_manager, BceSceneVuln, n);
                vuln_build_hub(app, n);
                view_dispatcher_switch_to_view(app->view_dispatcher, BceViewSubmenu);
            }
            return true;
        }
        if(event.event == VULN_VIEW) {
            text_box_set_text(app->text_box, furi_string_get_cstr(app->text_box_store));
            text_box_set_focus(app->text_box, TextBoxFocusStart);
            app->char_subview = ST_REPORT;
            view_dispatcher_switch_to_view(app->view_dispatcher, BceViewTextBox);
            return true;
        }
        return true;
    }
    return false;
}

void ble_central_scene_vuln_on_exit(void* context) {
    BleCentralApp* app = context;
    submenu_reset(app->submenu);
    app->char_subview = ST_HUB;
}
