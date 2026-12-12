#include "../ble_central_app_i.h"
#include <stdio.h>

static void chr_item_cb(void* context, uint32_t index) {
    BleCentralApp* app = context;
    view_dispatcher_send_custom_event(app->view_dispatcher, index);
}

static void fmt_props(uint8_t p, char* out, size_t out_size) {
    snprintf(
        out, out_size, "%s%s%s%s%s",
        (p & 0x02) ? "R" : "",
        (p & 0x04) ? "w" : "",
        (p & 0x08) ? "W" : "",
        (p & 0x10) ? "N" : "",
        (p & 0x20) ? "I" : "");
}

void ble_central_scene_chars_on_enter(void* context) {
    BleCentralApp* app = context;
    submenu_reset(app->submenu);
    submenu_set_header(app->submenu, "Characteristics");
    const BceDevice* d = bce_engine_device(app->engine);
    BceService* s = d ? bce_device_service_at(d, app->sel_service_index) : NULL;
    if(s) {
        for(size_t i = 0; i < bce_service_char_count(s); i++) {
            BceCharacteristic* c = bce_service_char_at(s, i);
            char flags[8];
            fmt_props(bce_char_props(c), flags, sizeof(flags));
            char label[40];
            snprintf(
                label, sizeof(label), "%04X %s", bce_char_value_handle(c), flags[0] ? flags : "-");
            submenu_add_item(app->submenu, label, i, chr_item_cb, app);
        }
    }
    view_dispatcher_switch_to_view(app->view_dispatcher, BceViewSubmenu);
}

bool ble_central_scene_chars_on_event(void* context, SceneManagerEvent event) {
    BleCentralApp* app = context;
    if(event.type == SceneManagerEventTypeCustom && event.event < BCE_ENGINE_EVENT_BASE) {
        const BceDevice* d = bce_engine_device(app->engine);
        BceService* s = d ? bce_device_service_at(d, app->sel_service_index) : NULL;
        BceCharacteristic* c = s ? bce_service_char_at(s, event.event) : NULL;
        if(c) {
            app->sel_value_handle = bce_char_value_handle(c);
            app->sel_props = bce_char_props(c);
            scene_manager_next_scene(app->scene_manager, BceSceneChar);
        }
        return true;
    }
    return false;
}

void ble_central_scene_chars_on_exit(void* context) {
    BleCentralApp* app = context;
    submenu_reset(app->submenu);
}
