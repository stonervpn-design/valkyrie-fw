#include "rolljam_scene.h"

// Task 2 stub — replaced by the real capture flow in Task 3.

void rolljam_scene_rollback_capture_on_enter(void* context) {
    RollJamApp* app = context;
    widget_reset(app->widget);
    widget_add_string_element(
        app->widget, 64, 20, AlignCenter, AlignTop, FontPrimary, "RollBack");
    widget_add_string_element(
        app->widget, 64, 38, AlignCenter, AlignTop, FontSecondary, "capture stub");
    view_dispatcher_switch_to_view(app->view_dispatcher, RollJamViewWidget);
}

bool rolljam_scene_rollback_capture_on_event(void* context, SceneManagerEvent event) {
    RollJamApp* app = context;
    if(event.type == SceneManagerEventTypeBack) {
        scene_manager_search_and_switch_to_another_scene(app->scene_manager, RollJamSceneMenu);
        return true;
    }
    return false;
}

void rolljam_scene_rollback_capture_on_exit(void* context) {
    RollJamApp* app = context;
    widget_reset(app->widget);
}
