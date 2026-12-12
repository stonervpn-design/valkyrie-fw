#include "../ble_central_app_i.h"

void ble_central_scene_gate_on_enter(void* context) {
    BleCentralApp* app = context;
    widget_reset(app->widget);
    widget_add_string_element(
        app->widget, 64, 6, AlignCenter, AlignTop, FontPrimary, "Needs Full BLE stack");
    widget_add_string_multiline_element(
        app->widget,
        64,
        24,
        AlignCenter,
        AlignTop,
        FontSecondary,
        "This Flipper is on the Light\nradio stack and cannot act\nas a BLE central.\nFlash the Full BLE stack\nto use this app.");
    view_dispatcher_switch_to_view(app->view_dispatcher, BceViewWidget);
}

bool ble_central_scene_gate_on_event(void* context, SceneManagerEvent event) {
    UNUSED(context);
    UNUSED(event);
    return false; /* back exits (no previous scene) */
}

void ble_central_scene_gate_on_exit(void* context) {
    BleCentralApp* app = context;
    widget_reset(app->widget);
}
