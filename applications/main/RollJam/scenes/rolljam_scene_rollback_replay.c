#include "rolljam_scene.h"

// Task 2 stub — replaced by the real replay/re-fire/save/load flow in Tasks 4-6.

void rolljam_scene_rollback_replay_on_enter(void* context) {
    RollJamApp* app = context;
    widget_reset(app->widget);
    widget_add_string_element(
        app->widget, 64, 20, AlignCenter, AlignTop, FontPrimary, "RollBack");
    widget_add_string_element(
        app->widget, 64, 38, AlignCenter, AlignTop, FontSecondary, "replay stub");
    view_dispatcher_switch_to_view(app->view_dispatcher, RollJamViewWidget);
}

bool rolljam_scene_rollback_replay_on_event(void* context, SceneManagerEvent event) {
    RollJamApp* app = context;
    if(event.type == SceneManagerEventTypeBack) {
        scene_manager_search_and_switch_to_another_scene(app->scene_manager, RollJamSceneMenu);
        return true;
    }
    return false;
}

void rolljam_scene_rollback_replay_on_exit(void* context) {
    RollJamApp* app = context;
    widget_reset(app->widget);
}
