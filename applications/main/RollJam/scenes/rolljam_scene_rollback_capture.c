#include "rolljam_scene.h"
#include "../helpers/rolljam_receiver.h"
#include "../helpers/rolljam_decode.h"
#include <stdio.h>

// RollBack capture: record N consecutive rolling codes from the owner's fob
// (no jamming). The captured sequence is replayed (Task 4) in a chosen order
// and repeat count to roll the receiver's counter window back so previously
// seen codes are accepted again; the last captured frame is kept as a re-usable
// "held" unlock (rb_hold_slot).

static void rollback_draw(RollJamApp* app) {
    char line[32];
    widget_reset(app->widget);
    widget_add_string_element(
        app->widget, 64, 2, AlignCenter, AlignTop, FontPrimary, "RollBack");

    snprintf(line, sizeof(line), "Captured %d / %d", (int)app->pwn_captured, (int)app->pwn_target);
    widget_add_string_element(
        app->widget, 64, 18, AlignCenter, AlignTop, FontSecondary, line);

    char rxl[28];
    snprintf(rxl, sizeof(rxl), "%s  %d dBm",
             app->radio_is_external ? hw_names[app->hw_index] : "Int",
             (int)rolljam_capture_get_rssi());
    widget_add_string_element(
        app->widget, 64, 32, AlignCenter, AlignTop, FontSecondary, rxl);
    widget_add_string_element(
        app->widget, 64, 44, AlignCenter, AlignTop, FontPrimary, "PRESS KEYFOB");
    widget_add_string_element(
        app->widget, 64, 56, AlignCenter, AlignTop, FontSecondary, "[BACK] cancel");
}

static void rollback_capture_timer_callback(void* context) {
    RollJamApp* app = context;
    rolljam_capture_sample_rssi(app);
    static uint8_t redraw = 0;
    if(++redraw >= 4) { // refresh the live RSSI readout ~every 120 ms
        redraw = 0;
        rollback_draw(app);
    }
    if(app->pwn_captured >= app->pwn_target) return;
    if(app->pwn_seq[app->pwn_captured].size >= 20 &&
       rolljam_signal_is_valid(&app->pwn_seq[app->pwn_captured])) {
        view_dispatcher_send_custom_event(app->view_dispatcher, RollJamEventRollBackCaptured);
    }
}

void rolljam_scene_rollback_capture_on_enter(void* context) {
    RollJamApp* app = context;

    if(app->pwn_target == 0 || app->pwn_target > ROLLJAM_PWN_MAX) {
        app->pwn_target = pwn_count_values[app->pwn_count_index];
    }
    app->pwn_captured = 0;

    rolljam_radio_open(app);
    rollback_draw(app);
    view_dispatcher_switch_to_view(app->view_dispatcher, RollJamViewWidget);

    rolljam_pwn_capture_start(app, 0);
    notification_message(app->notification, &sequence_blink_blue_100);

    FuriTimer* timer =
        furi_timer_alloc(rollback_capture_timer_callback, FuriTimerTypePeriodic, app);
    furi_timer_start(timer, 10); // fast enough to catch a brief fob RSSI burst
    scene_manager_set_scene_state(app->scene_manager, RollJamSceneRollBackCapture, (uint32_t)timer);

    FURI_LOG_I(TAG, "RollBack: capturing %d consecutive codes", (int)app->pwn_target);
}

bool rolljam_scene_rollback_capture_on_event(void* context, SceneManagerEvent event) {
    RollJamApp* app = context;

    if(event.type == SceneManagerEventTypeCustom) {
        if(event.event == RollJamEventRollBackCaptured) {
            uint8_t slot = app->pwn_captured;
            rolljam_capture_stop(app);

            if(!rolljam_signal_is_valid(&app->pwn_seq[slot])) {
                FURI_LOG_W(TAG, "RollBack: false capture on slot %d, retrying", (int)slot);
                app->pwn_seq[slot].size = 0;
                app->pwn_seq[slot].valid = false;
                furi_delay_ms(50);
                rolljam_pwn_capture_start(app, slot);
                return true;
            }

            // Decode-verify BEFORE cleanup quantises the timing.
            rolljam_decode_describe(
                &app->pwn_seq[slot], app->decode_info[slot], sizeof(app->decode_info[slot]),
                &app->decode_cnt[slot], &app->decode_has_cnt[slot]);
            if(app->decode_info[slot][0] == '\0')
                snprintf(app->decode_info[slot], sizeof(app->decode_info[slot]), "raw/undecoded");

            rolljam_signal_cleanup(&app->pwn_seq[slot]);
            app->pwn_seq[slot].valid = true;
            app->pwn_captured++;
            notification_message(app->notification, &sequence_success);
            FURI_LOG_I(TAG, "RollBack: code %d/%d captured (size=%d) [%s]",
                       (int)app->pwn_captured, (int)app->pwn_target,
                       (int)app->pwn_seq[slot].size, app->decode_info[slot]);

            if(app->pwn_captured >= app->pwn_target) {
                // Hold the last captured frame as the re-usable unlock.
                app->rb_hold_slot = app->pwn_captured - 1;
                scene_manager_next_scene(app->scene_manager, RollJamSceneRollBackReplay);
                return true;
            }

            // Capture the next consecutive code.
            rollback_draw(app);
            furi_delay_ms(50);
            rolljam_pwn_capture_start(app, app->pwn_captured);
            return true;
        }
    } else if(event.type == SceneManagerEventTypeBack) {
        FURI_LOG_I(TAG, "RollBack capture: cancelled");
        rolljam_capture_stop(app);
        rolljam_radio_close(app);
        scene_manager_search_and_switch_to_another_scene(app->scene_manager, RollJamSceneMenu);
        return true;
    }
    return false;
}

void rolljam_scene_rollback_capture_on_exit(void* context) {
    RollJamApp* app = context;
    FuriTimer* timer =
        (FuriTimer*)scene_manager_get_scene_state(app->scene_manager, RollJamSceneRollBackCapture);
    if(timer) {
        furi_timer_stop(timer);
        furi_timer_free(timer);
    }
    if(app->raw_capture_active) rolljam_capture_stop(app);
    widget_reset(app->widget);
}
