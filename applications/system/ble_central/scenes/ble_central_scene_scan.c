#include "../ble_central_app_i.h"
#include <stdio.h>

static void scan_item_cb(void* context, uint32_t index) {
    BleCentralApp* app = context;
    view_dispatcher_send_custom_event(app->view_dispatcher, index);
}

static void scan_rebuild(BleCentralApp* app) {
    submenu_reset(app->submenu);
    submenu_set_header(app->submenu, "BLE scan (Back=stop)");
    size_t n = bce_engine_scan_count(app->engine);
    for(size_t i = 0; i < n; i++) {
        BceScanEntry e;
        if(!bce_engine_scan_at(app->engine, i, &e)) continue;
        char label[48];
        const char* id = e.name[0] ? e.name : NULL;
        if(id) {
            snprintf(label, sizeof(label), "%s %ddB", id, e.rssi);
        } else {
            snprintf(
                label,
                sizeof(label),
                "%02X:%02X:%02X:%02X:%02X:%02X %ddB",
                e.addr[0],
                e.addr[1],
                e.addr[2],
                e.addr[3],
                e.addr[4],
                e.addr[5],
                e.rssi);
        }
        submenu_add_item(app->submenu, label, i, scan_item_cb, app);
    }
    scene_manager_set_scene_state(app->scene_manager, BceSceneScan, n);
}

void ble_central_scene_scan_on_enter(void* context) {
    BleCentralApp* app = context;
    bce_engine_scan_clear(app->engine);
    scan_rebuild(app);
    bce_engine_scan_start(app->engine);
    view_dispatcher_switch_to_view(app->view_dispatcher, BceViewSubmenu);
}

bool ble_central_scene_scan_on_event(void* context, SceneManagerEvent event) {
    BleCentralApp* app = context;
    if(event.type == SceneManagerEventTypeTick) {
        size_t shown = scene_manager_get_scene_state(app->scene_manager, BceSceneScan);
        if(bce_engine_scan_count(app->engine) != shown) scan_rebuild(app);
        return true;
    }
    if(event.type == SceneManagerEventTypeCustom && event.event < BCE_ENGINE_EVENT_BASE) {
        BceScanEntry e;
        if(bce_engine_scan_at(app->engine, event.event, &e)) {
            memcpy(app->sel_addr, e.addr, 6);
            app->sel_addr_type = e.addr_type;
            app->sel_profile_name = e.profile_name;
            app->sel_profile_class = e.profile_class;
            bce_engine_scan_stop(app->engine);
            scene_manager_next_scene(app->scene_manager, BceSceneDevice);
        }
        return true;
    }
    return false;
}

void ble_central_scene_scan_on_exit(void* context) {
    BleCentralApp* app = context;
    bce_engine_scan_stop(app->engine);
    submenu_reset(app->submenu);
}
