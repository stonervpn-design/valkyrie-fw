#include "../ble_central_app_i.h"
#include "../profiles/bce_profile_menus.h"
#include <stdio.h>

#define DEV_EXPLORE    1
#define DEV_PROFILE    2
#define DEV_CAPTURE    3
#define DEV_VULN       4
#define DEV_DISCONNECT 5

/* scene state */
#define DEV_STATE_CONNECTING 0
#define DEV_STATE_CONNECTED  1
#define DEV_STATE_FAILED     2

static void dev_item_cb(void* context, uint32_t index) {
    BleCentralApp* app = context;
    view_dispatcher_send_custom_event(app->view_dispatcher, index);
}

static void dev_build_menu(BleCentralApp* app) {
    submenu_reset(app->submenu);
    submenu_set_header(
        app->submenu, app->sel_profile_name ? app->sel_profile_name : "Connected");
    submenu_add_item(app->submenu, "Explore GATT", DEV_EXPLORE, dev_item_cb, app);
    const char* plabel = bce_profile_class_action_label(app->sel_profile_class);
    if(plabel) submenu_add_item(app->submenu, plabel, DEV_PROFILE, dev_item_cb, app);
    submenu_add_item(app->submenu, "Capture to SD", DEV_CAPTURE, dev_item_cb, app);
    submenu_add_item(app->submenu, "Vuln Hunt", DEV_VULN, dev_item_cb, app);
    submenu_add_item(app->submenu, "Disconnect", DEV_DISCONNECT, dev_item_cb, app);
}

void ble_central_scene_device_on_enter(void* context) {
    BleCentralApp* app = context;
    app->subscribed = false;
    scene_manager_set_scene_state(app->scene_manager, BceSceneDevice, DEV_STATE_CONNECTING);
    view_dispatcher_switch_to_view(app->view_dispatcher, BceViewLoading);
    bce_engine_connect(app->engine, app->sel_addr, app->sel_addr_type);
}

bool ble_central_scene_device_on_event(void* context, SceneManagerEvent event) {
    BleCentralApp* app = context;

    if(event.type == SceneManagerEventTypeBack) {
        bce_engine_disconnect(app->engine);
        return false; /* pop back to scan */
    }

    if(event.type == SceneManagerEventTypeCustom) {
        if(event.event >= BCE_ENGINE_EVENT_BASE) {
            BceEngineEvent evt = (BceEngineEvent)(event.event - BCE_ENGINE_EVENT_BASE);
            switch(evt) {
            case BceEvtEnumerated:
                scene_manager_set_scene_state(
                    app->scene_manager, BceSceneDevice, DEV_STATE_CONNECTED);
                dev_build_menu(app);
                view_dispatcher_switch_to_view(app->view_dispatcher, BceViewSubmenu);
                break;
            case BceEvtConnectFailed: {
                scene_manager_set_scene_state(
                    app->scene_manager, BceSceneDevice, DEV_STATE_FAILED);
                widget_reset(app->widget);
                char msg[48];
                snprintf(
                    msg, sizeof(msg), "Connect failed\nstatus 0x%02X",
                    bce_engine_last_status(app->engine));
                widget_add_string_multiline_element(
                    app->widget, 64, 24, AlignCenter, AlignTop, FontSecondary, msg);
                view_dispatcher_switch_to_view(app->view_dispatcher, BceViewWidget);
                break;
            }
            case BceEvtDisconnected:
                scene_manager_previous_scene(app->scene_manager);
                break;
            default:
                break;
            }
            return true;
        }
        /* menu selections */
        switch(event.event) {
        case DEV_EXPLORE:
        case DEV_PROFILE:
            scene_manager_next_scene(app->scene_manager, BceSceneServices);
            break;
        case DEV_CAPTURE:
            scene_manager_next_scene(app->scene_manager, BceSceneCapture);
            break;
        case DEV_VULN:
            scene_manager_next_scene(app->scene_manager, BceSceneVuln);
            break;
        case DEV_DISCONNECT:
            bce_engine_disconnect(app->engine);
            break;
        default:
            break;
        }
        return true;
    }
    return false;
}

void ble_central_scene_device_on_exit(void* context) {
    BleCentralApp* app = context;
    submenu_reset(app->submenu);
    widget_reset(app->widget);
}
