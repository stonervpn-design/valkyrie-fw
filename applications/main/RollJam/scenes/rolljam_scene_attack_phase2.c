#include "rolljam_scene.h"
#include "../helpers/rolljam_cc1101_ext.h"
#include "../helpers/rolljam_receiver.h"
#include "../helpers/rolljam_decode.h"

// Gates the "PRESS KEYFOB AGAIN" prompt on seed completion so a fast second
// press can't land in the jammer-peak seed window and poison the threshold.
static bool phase2_prompted = false;

static void phase2_draw(RollJamApp* app, bool armed) {
    widget_reset(app->widget);
    widget_add_string_element(
        app->widget, 64, 2, AlignCenter, AlignTop, FontPrimary, "PHASE 2 / 4");
    widget_add_string_element(
        app->widget, 64, 16, AlignCenter, AlignTop, FontSecondary, "1st code CAPTURED!");
    widget_add_string_element(
        app->widget, 64, 28, AlignCenter, AlignTop, FontSecondary, "Still jamming...");
    widget_add_string_element(
        app->widget, 64, 42, AlignCenter, AlignTop, FontPrimary,
        armed ? "PRESS KEYFOB AGAIN" : "Calibrating...");
    widget_add_string_element(
        app->widget, 64, 56, AlignCenter, AlignTop, FontSecondary, "[BACK] cancel");
}

static void phase2_timer_callback(void* context) {
    RollJamApp* app = context;

    rolljam_capture_sample_rssi(app); // feed the jammer-peak squelch (Phase 2 missed this)

    if(!phase2_prompted && rolljam_capture_seed_ready()) {
        phase2_prompted = true;
        phase2_draw(app, true);
    }

    if(app->signal_second.size >= 20 &&
       rolljam_signal_is_valid(&app->signal_second)) {
        view_dispatcher_send_custom_event(
            app->view_dispatcher, RollJamEventSignalCaptured);
    }
}

void rolljam_scene_attack_phase2_on_enter(void* context) {
    RollJamApp* app = context;

    phase2_prompted = false;
    phase2_draw(app, false); // "Calibrating..." until the seed completes

    view_dispatcher_switch_to_view(app->view_dispatcher, RollJamViewWidget);

    memset(app->signal_second.data, 0, sizeof(app->signal_second.data));
    app->signal_second.size  = 0;
    app->signal_second.valid = false;

    rolljam_capture_stop(app);
    furi_delay_ms(50);
    rolljam_capture_start(app);

    notification_message(app->notification, &sequence_blink_yellow_100);

    FuriTimer* timer = furi_timer_alloc(
        phase2_timer_callback, FuriTimerTypePeriodic, app);
    furi_timer_start(timer, 10); // fast enough to seed + catch a brief fob RSSI burst

    scene_manager_set_scene_state(
        app->scene_manager, RollJamSceneAttackPhase2, (uint32_t)timer);

    FURI_LOG_I(TAG, "Phase2: waiting for 2nd keyfob press...");
}

bool rolljam_scene_attack_phase2_on_event(void* context, SceneManagerEvent event) {
    RollJamApp* app = context;

    if(event.type == SceneManagerEventTypeCustom) {
        if(event.event == RollJamEventSignalCaptured) {
            rolljam_capture_stop(app);

            if(!rolljam_signal_is_valid(&app->signal_second)) {
                FURI_LOG_W(TAG, "Phase2: false capture, restarting RX...");
                app->signal_second.size  = 0;
                app->signal_second.valid = false;
                phase2_prompted = false;
                phase2_draw(app, false); // re-seed, re-gate the prompt
                furi_delay_ms(50);
                rolljam_capture_start(app);
                return true;
            }

            // Decode-verify BEFORE cleanup quantises the timing (slot 1).
            rolljam_decode_describe(
                &app->signal_second, app->decode_info[1], sizeof(app->decode_info[1]),
                &app->decode_cnt[1], &app->decode_has_cnt[1]);

            rolljam_signal_cleanup(&app->signal_second);
            app->signal_second.valid = true;

            notification_message(app->notification, &sequence_success);
            FURI_LOG_I(TAG, "Phase2: 2nd signal captured! size=%d decode=%s",
                       (int)app->signal_second.size,
                       app->decode_info[1][0] ? app->decode_info[1] : "raw");

            rolljam_capture_stop(app);
            scene_manager_next_scene(app->scene_manager, RollJamSceneAttackPhase3);
            return true;
        }
    } else if(event.type == SceneManagerEventTypeBack) {
        FURI_LOG_I(TAG, "Phase2: cancelled");
        rolljam_capture_stop(app);
        rolljam_jammer_stop(app);
        scene_manager_search_and_switch_to_another_scene(
            app->scene_manager, RollJamSceneMenu);
        return true;
    }
    return false;
}

void rolljam_scene_attack_phase2_on_exit(void* context) {
    RollJamApp* app = context;

    FuriTimer* timer = (FuriTimer*)scene_manager_get_scene_state(
        app->scene_manager, RollJamSceneAttackPhase2);
    if(timer) {
        furi_timer_stop(timer);
        furi_timer_free(timer);
    }

    widget_reset(app->widget);
}
