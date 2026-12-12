#include "../ble_central_app_i.h"
#include <stdio.h>

static void svc_item_cb(void* context, uint32_t index) {
    BleCentralApp* app = context;
    view_dispatcher_send_custom_event(app->view_dispatcher, index);
}

static void fmt_uuid(const uint8_t* uuid, uint8_t len, char* out, size_t out_size) {
    if(len == 2) {
        snprintf(out, out_size, "0x%02X%02X", uuid[1], uuid[0]);
    } else if(len == 16) {
        /* last 4 bytes (big-endian) are usually enough to tell vendor UUIDs apart */
        snprintf(out, out_size, "%02X%02X..%02X%02X", uuid[15], uuid[14], uuid[1], uuid[0]);
    } else {
        snprintf(out, out_size, "uuid%u", len);
    }
}

void ble_central_scene_services_on_enter(void* context) {
    BleCentralApp* app = context;
    submenu_reset(app->submenu);
    submenu_set_header(app->submenu, "Services");
    const BceDevice* d = bce_engine_device(app->engine);
    if(d) {
        for(size_t i = 0; i < bce_device_service_count(d); i++) {
            BceService* s = bce_device_service_at(d, i);
            uint8_t ulen = 0;
            const uint8_t* u = bce_service_uuid(s, &ulen);
            char uuid[24];
            fmt_uuid(u, ulen, uuid, sizeof(uuid));
            char label[48];
            snprintf(
                label, sizeof(label), "%s (%u chr)", uuid, (unsigned)bce_service_char_count(s));
            submenu_add_item(app->submenu, label, i, svc_item_cb, app);
        }
    }
    view_dispatcher_switch_to_view(app->view_dispatcher, BceViewSubmenu);
}

bool ble_central_scene_services_on_event(void* context, SceneManagerEvent event) {
    BleCentralApp* app = context;
    if(event.type == SceneManagerEventTypeCustom && event.event < BCE_ENGINE_EVENT_BASE) {
        app->sel_service_index = event.event;
        scene_manager_next_scene(app->scene_manager, BceSceneChars);
        return true;
    }
    return false;
}

void ble_central_scene_services_on_exit(void* context) {
    BleCentralApp* app = context;
    submenu_reset(app->submenu);
}
