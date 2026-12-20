#include "rolljam_scene.h"
#include "../helpers/rolljam_receiver.h"
#include "../helpers/rolljam_decode.h"
#include <stdio.h>

// Persists while DialogEx shows it.
static char s_pwn_text[128];

static void rollingpwn_replay_dialog_callback(DialogExResult result, void* context) {
    RollJamApp* app = context;
    if(result == DialogExResultLeft) {
        view_dispatcher_send_custom_event(app->view_dispatcher, RollJamEventSaveSignal);
    } else if(result == DialogExResultRight) {
        view_dispatcher_send_custom_event(app->view_dispatcher, RollJamEventReplayNow);
    }
}

static void rollingpwn_replay_show_menu(RollJamApp* app) {
    // Decode-verify: decode any slot not already decoded (e.g. a loaded
    // sequence) and show whether the captured counters are consecutive.
    for(uint8_t i = 0; i < app->pwn_captured && i < ROLLJAM_PWN_MAX; i++) {
        if(app->decode_info[i][0] == '\0') rolljam_decode_slot(app, i);
    }
    char summary[32];
    rolljam_decode_sequence_summary(app, summary, sizeof(summary));

    snprintf(
        s_pwn_text,
        sizeof(s_pwn_text),
        "%d codes ready.\n%s\nReplay to roll the window.",
        (int)app->pwn_captured, summary);

    dialog_ex_reset(app->dialog_ex);
    dialog_ex_set_header(app->dialog_ex, "RollingPWN", 64, 2, AlignCenter, AlignTop);
    dialog_ex_set_text(app->dialog_ex, s_pwn_text, 64, 18, AlignCenter, AlignTop);
    dialog_ex_set_left_button_text(app->dialog_ex, "Save");
    dialog_ex_set_right_button_text(app->dialog_ex, "Replay");
    dialog_ex_set_result_callback(app->dialog_ex, rollingpwn_replay_dialog_callback);
    dialog_ex_set_context(app->dialog_ex, app);
    view_dispatcher_switch_to_view(app->view_dispatcher, RollJamViewDialogEx);
}

void rolljam_scene_rollingpwn_replay_on_enter(void* context) {
    RollJamApp* app = context;
    FURI_LOG_I(TAG, "RollingPWN replay: %d codes captured", (int)app->pwn_captured);
    rollingpwn_replay_show_menu(app);
}

bool rolljam_scene_rollingpwn_replay_on_event(void* context, SceneManagerEvent event) {
    RollJamApp* app = context;

    if(event.type == SceneManagerEventTypeCustom) {
        if(event.event == RollJamEventReplayNow) {
            popup_reset(app->popup);
            popup_set_header(app->popup, "Transmitting...", 64, 20, AlignCenter, AlignCenter);
            popup_set_text(
                app->popup, "Replaying sequence", 64, 38, AlignCenter, AlignCenter);
            view_dispatcher_switch_to_view(app->view_dispatcher, RollJamViewPopup);

            rolljam_pwn_replay(app);
            notification_message(app->notification, &sequence_success);

            popup_set_header(app->popup, "Done!", 64, 20, AlignCenter, AlignCenter);
            popup_set_text(
                app->popup,
                "Sequence transmitted.\nTry target, or [BACK].",
                64, 38, AlignCenter, AlignCenter);
            popup_set_timeout(app->popup, 4000);
            popup_enable_timeout(app->popup);
            return true;

        } else if(event.event == RollJamEventSaveSignal) {
            rolljam_pwn_save_all(app);

            popup_reset(app->popup);
            popup_set_header(app->popup, "Saved!", 64, 20, AlignCenter, AlignCenter);
            popup_set_text(
                app->popup,
                "Codes saved to:\n/ext/subghz/RJPWN_*\n\nPress Back",
                64, 36, AlignCenter, AlignCenter);
            popup_set_timeout(app->popup, 5000);
            popup_enable_timeout(app->popup);
            view_dispatcher_switch_to_view(app->view_dispatcher, RollJamViewPopup);
            notification_message(app->notification, &sequence_success);
            return true;
        }
    } else if(event.type == SceneManagerEventTypeBack) {
        rolljam_radio_close(app);
        scene_manager_search_and_switch_to_another_scene(app->scene_manager, RollJamSceneMenu);
        return true;
    }
    return false;
}

void rolljam_scene_rollingpwn_replay_on_exit(void* context) {
    RollJamApp* app = context;
    dialog_ex_reset(app->dialog_ex);
    popup_reset(app->popup);
}
