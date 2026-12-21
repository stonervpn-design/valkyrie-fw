#include "rolljam_scene.h"
#include "../helpers/rolljam_receiver.h"
#include "../helpers/rolljam_decode.h"
#include <dialogs/dialogs.h>
#include <stdio.h>

// RollBack replay: an action list over the captured sequence.
//  Replay  — send the sequence (Order x Repeat) to roll the counter window back.
//  Re-fire — re-transmit the held unlock frame (rb_hold_slot) on demand.
//  Save    — write the sequence to one /ext/subghz/RB_*.sub (Task 5).
//  Load    — restore a saved sequence from SD (Task 6).

enum {
    RB_ROW_REPLAY = 0,
    RB_ROW_REFIRE,
    RB_ROW_SAVE,
    RB_ROW_LOAD,
};

// Scene-state view tracker: 0 = action list, 1 = progress popup.
enum { RB_VIEW_LIST = 0, RB_VIEW_POPUP = 1 };

static void rb_replay_enter_cb(void* context, uint32_t index) {
    RollJamApp* app = context;
    switch(index) {
    case RB_ROW_REPLAY:
        view_dispatcher_send_custom_event(app->view_dispatcher, RollJamEventReplayNow);
        break;
    case RB_ROW_REFIRE:
        view_dispatcher_send_custom_event(app->view_dispatcher, RollJamEventReFire);
        break;
    case RB_ROW_SAVE:
        view_dispatcher_send_custom_event(app->view_dispatcher, RollJamEventSaveSignal);
        break;
    case RB_ROW_LOAD:
        view_dispatcher_send_custom_event(app->view_dispatcher, RollJamEventLoad);
        break;
    default:
        break;
    }
}

static void rb_replay_build_list(RollJamApp* app) {
    char val[24];
    variable_item_list_reset(app->var_item_list);

    // Decode-verify: decode any slot not already decoded (e.g. a loaded
    // sequence) so the "Decoded" row reflects what is actually loaded.
    for(uint8_t i = 0; i < app->pwn_captured && i < ROLLJAM_PWN_MAX; i++) {
        if(app->decode_info[i][0] == '\0') rolljam_decode_slot(app, i);
    }

    VariableItem* it;
    it = variable_item_list_add(app->var_item_list, "Replay seq", 1, NULL, app);
    snprintf(val, sizeof(val), "%dx %s",
             (int)rb_repeat_values[app->rb_repeat_index],
             rb_order_names[app->rb_order_index]);
    variable_item_set_current_value_text(it, val);

    it = variable_item_list_add(app->var_item_list, "Re-fire held", 1, NULL, app);
    snprintf(val, sizeof(val), "slot %d", (int)(app->rb_hold_slot + 1));
    variable_item_set_current_value_text(it, val);

    it = variable_item_list_add(app->var_item_list, "Save seq", 1, NULL, app);
    snprintf(val, sizeof(val), "%d codes", (int)app->pwn_captured);
    variable_item_set_current_value_text(it, val);

    variable_item_list_add(app->var_item_list, "Load seq", 0, NULL, app);

    // Continuity verdict over the loaded/captured sequence.
    char summary[32];
    rolljam_decode_sequence_summary(app, summary, sizeof(summary));
    it = variable_item_list_add(app->var_item_list, "Decoded", 1, NULL, app);
    variable_item_set_current_value_text(it, summary);

    variable_item_list_set_enter_callback(app->var_item_list, rb_replay_enter_cb, app);
    view_dispatcher_switch_to_view(app->view_dispatcher, RollJamViewVarItemList);
}

static bool rb_browse_and_load(RollJamApp* app) {
    DialogsApp* dialogs = furi_record_open(RECORD_DIALOGS);
    FuriString* start = furi_string_alloc_set("/ext/subghz");
    FuriString* result = furi_string_alloc();
    DialogsFileBrowserOptions opts;
    dialog_file_browser_set_basic_options(&opts, ".sub", NULL);
    opts.base_path = "/ext/subghz";
    bool picked = dialog_file_browser_show(dialogs, result, start, &opts);
    bool loaded = false;
    if(picked) {
        loaded = rolljam_rb_load_seq(app, furi_string_get_cstr(result));
    }
    furi_string_free(start);
    furi_string_free(result);
    furi_record_close(RECORD_DIALOGS);
    return loaded;
}

static void rb_show_popup(RollJamApp* app, const char* header, const char* text) {
    popup_reset(app->popup);
    popup_set_header(app->popup, header, 64, 18, AlignCenter, AlignCenter);
    popup_set_text(app->popup, text, 64, 38, AlignCenter, AlignCenter);
    view_dispatcher_switch_to_view(app->view_dispatcher, RollJamViewPopup);
    scene_manager_set_scene_state(app->scene_manager, RollJamSceneRollBackReplay, RB_VIEW_POPUP);
}

void rolljam_scene_rollback_replay_on_enter(void* context) {
    RollJamApp* app = context;
    FURI_LOG_I(TAG, "RollBack replay: %d codes captured", (int)app->pwn_captured);
    scene_manager_set_scene_state(app->scene_manager, RollJamSceneRollBackReplay, RB_VIEW_LIST);
    rb_replay_build_list(app);
}

bool rolljam_scene_rollback_replay_on_event(void* context, SceneManagerEvent event) {
    RollJamApp* app = context;

    if(event.type == SceneManagerEventTypeCustom) {
        if(event.event == RollJamEventReplayNow) {
            rb_show_popup(app, "Transmitting...", "Replaying sequence");
            rolljam_rollback_replay(
                app,
                app->rb_order_index == RBOrder_Reverse,
                rb_repeat_values[app->rb_repeat_index]);
            notification_message(app->notification, &sequence_success);
            rb_show_popup(app, "Done!", "Press Back");
            return true;
        } else if(event.event == RollJamEventReFire) {
            if(app->rb_hold_slot < app->pwn_captured &&
               app->pwn_seq[app->rb_hold_slot].valid &&
               app->pwn_seq[app->rb_hold_slot].size > 0) {
                rb_show_popup(app, "Re-firing", "Held unlock");
                rolljam_transmit_signal(app, &app->pwn_seq[app->rb_hold_slot]);
                notification_message(app->notification, &sequence_success);
                rb_show_popup(app, "Done!", "Press Back");
            } else {
                FURI_LOG_W(TAG, "RollBack re-fire: no valid held code (slot %d)",
                           (int)app->rb_hold_slot);
                rb_show_popup(app, "No held code", "Capture first");
            }
            return true;
        } else if(event.event == RollJamEventSaveSignal) {
            rolljam_rb_save_seq(app);
            notification_message(app->notification, &sequence_success);
            rb_show_popup(app, "Saved!", "/ext/subghz/RB_*");
            return true;
        } else if(event.event == RollJamEventLoad) {
            if(rb_browse_and_load(app)) {
                notification_message(app->notification, &sequence_success);
                scene_manager_set_scene_state(
                    app->scene_manager, RollJamSceneRollBackReplay, RB_VIEW_LIST);
                rb_replay_build_list(app);
            }
            return true;
        }
    } else if(event.type == SceneManagerEventTypeBack) {
        uint32_t view =
            scene_manager_get_scene_state(app->scene_manager, RollJamSceneRollBackReplay);
        if(view == RB_VIEW_POPUP) {
            // Return to the action list so Replay/Re-fire can be repeated.
            scene_manager_set_scene_state(
                app->scene_manager, RollJamSceneRollBackReplay, RB_VIEW_LIST);
            rb_replay_build_list(app);
            return true;
        }
        rolljam_radio_close(app);
        scene_manager_search_and_switch_to_another_scene(app->scene_manager, RollJamSceneMenu);
        return true;
    }
    return false;
}

void rolljam_scene_rollback_replay_on_exit(void* context) {
    RollJamApp* app = context;
    variable_item_list_reset(app->var_item_list);
    popup_reset(app->popup);
}
