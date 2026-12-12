#include "ble_central_app_i.h"

static void bce_engine_event_cb(BceEngineEvent evt, void* ctx) {
    BleCentralApp* app = ctx;
    view_dispatcher_send_custom_event(app->view_dispatcher, BCE_ENGINE_EVENT(evt));
}

static bool bce_custom_event_callback(void* context, uint32_t event) {
    BleCentralApp* app = context;
    return scene_manager_handle_custom_event(app->scene_manager, event);
}

static bool bce_back_event_callback(void* context) {
    BleCentralApp* app = context;
    return scene_manager_handle_back_event(app->scene_manager);
}

static void bce_tick_event_callback(void* context) {
    BleCentralApp* app = context;
    scene_manager_handle_tick_event(app->scene_manager);
}

BleCentralApp* ble_central_app_alloc(void) {
    BleCentralApp* app = malloc(sizeof(BleCentralApp));
    memset(app, 0, sizeof(BleCentralApp));

    app->scene_manager = scene_manager_alloc(&ble_central_scene_handlers, app);
    app->view_dispatcher = view_dispatcher_alloc();
    view_dispatcher_set_event_callback_context(app->view_dispatcher, app);
    view_dispatcher_set_custom_event_callback(app->view_dispatcher, bce_custom_event_callback);
    view_dispatcher_set_navigation_event_callback(app->view_dispatcher, bce_back_event_callback);
    view_dispatcher_set_tick_event_callback(app->view_dispatcher, bce_tick_event_callback, 500);

    app->gui = furi_record_open(RECORD_GUI);
    view_dispatcher_attach_to_gui(app->view_dispatcher, app->gui, ViewDispatcherTypeFullscreen);

    app->submenu = submenu_alloc();
    view_dispatcher_add_view(app->view_dispatcher, BceViewSubmenu, submenu_get_view(app->submenu));
    app->widget = widget_alloc();
    view_dispatcher_add_view(app->view_dispatcher, BceViewWidget, widget_get_view(app->widget));
    app->text_box = text_box_alloc();
    app->text_box_store = furi_string_alloc();
    view_dispatcher_add_view(app->view_dispatcher, BceViewTextBox, text_box_get_view(app->text_box));
    app->byte_input = byte_input_alloc();
    view_dispatcher_add_view(
        app->view_dispatcher, BceViewByteInput, byte_input_get_view(app->byte_input));
    app->loading = loading_alloc();
    view_dispatcher_add_view(app->view_dispatcher, BceViewLoading, loading_get_view(app->loading));

    app->storage = furi_record_open(RECORD_STORAGE);
    app->engine = bce_engine_alloc();
    bce_engine_set_event_cb(app->engine, bce_engine_event_cb, app);

    return app;
}

void ble_central_app_free(BleCentralApp* app) {
    furi_assert(app);

    bce_engine_free(app->engine);

    view_dispatcher_remove_view(app->view_dispatcher, BceViewSubmenu);
    view_dispatcher_remove_view(app->view_dispatcher, BceViewWidget);
    view_dispatcher_remove_view(app->view_dispatcher, BceViewTextBox);
    view_dispatcher_remove_view(app->view_dispatcher, BceViewByteInput);
    view_dispatcher_remove_view(app->view_dispatcher, BceViewLoading);

    submenu_free(app->submenu);
    widget_free(app->widget);
    text_box_free(app->text_box);
    furi_string_free(app->text_box_store);
    byte_input_free(app->byte_input);
    loading_free(app->loading);

    view_dispatcher_free(app->view_dispatcher);
    scene_manager_free(app->scene_manager);

    furi_record_close(RECORD_STORAGE);
    furi_record_close(RECORD_GUI);
    free(app);
}

int32_t ble_central_app(void* p) {
    UNUSED(p);
    BleCentralApp* app = ble_central_app_alloc();

    if(bce_gate_should_block(bce_engine_stack_ok())) {
        scene_manager_next_scene(app->scene_manager, BceSceneGate);
    } else {
        scene_manager_next_scene(app->scene_manager, BceSceneScan);
    }

    view_dispatcher_run(app->view_dispatcher);
    ble_central_app_free(app);
    return 0;
}
