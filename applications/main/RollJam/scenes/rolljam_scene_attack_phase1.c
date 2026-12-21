#include "rolljam_scene.h"
#include "../helpers/rolljam_cc1101_ext.h"
#include "../helpers/rolljam_receiver.h"
#include "../helpers/rolljam_decode.h"
#include <stdio.h>

// Gates the "PRESS KEYFOB" prompt on seed completion (see Phase 2) so a fast
// first press can't poison the jammer-peak threshold.
static bool phase1_prompted = false;

static void phase1_draw(RollJamApp* app, bool armed) {
    const char* ext_name = hw_names[app->hw_index];
    const char* rx_name  = app->radio_is_external ? ext_name : "Internal";
    const char* jam_name = app->radio_is_external ? "Internal" : ext_name;

    char jam_line[32];
    char rx_line[28];
    if(app->jamming_active) {
        snprintf(jam_line, sizeof(jam_line), "Jam: %s", jam_name);
    } else {
        snprintf(jam_line, sizeof(jam_line), "Jam: none (RX only)");
    }
    snprintf(rx_line, sizeof(rx_line), "RX: %s", rx_name);

    widget_reset(app->widget);
    widget_add_string_element(
        app->widget, 64, 2, AlignCenter, AlignTop, FontPrimary, "PHASE 1 / 4");
    widget_add_string_element(
        app->widget, 64, 15, AlignCenter, AlignTop, FontSecondary, jam_line);
    widget_add_string_element(
        app->widget, 64, 27, AlignCenter, AlignTop, FontSecondary, rx_line);
    widget_add_string_element(
        app->widget, 64, 41, AlignCenter, AlignTop, FontPrimary,
        armed ? "PRESS KEYFOB NOW" : "Calibrating...");
    widget_add_string_element(
        app->widget, 64, 56, AlignCenter, AlignTop, FontSecondary, "[BACK] cancel");
}

static void phase1_timer_callback(void* context) {
    RollJamApp* app = context;

    rolljam_capture_sample_rssi(app); // feed the RSSI squelch

    if(!phase1_prompted && rolljam_capture_seed_ready()) {
        phase1_prompted = true;
        phase1_draw(app, true);
    }

    if(app->signal_first.size >= 20 &&
       rolljam_signal_is_valid(&app->signal_first)) {
        view_dispatcher_send_custom_event(
            app->view_dispatcher, RollJamEventSignalCaptured);
    }
}

void rolljam_scene_attack_phase1_on_enter(void* context) {
    RollJamApp* app = context;

    widget_reset(app->widget);
    widget_add_string_element(
        app->widget, 64, 2, AlignCenter, AlignTop,
        FontPrimary, "PHASE 1 / 4");
    widget_add_string_element(
        app->widget, 64, 16, AlignCenter, AlignTop,
        FontSecondary, "Starting...");
    widget_add_string_element(
        app->widget, 64, 56, AlignCenter, AlignTop,
        FontSecondary, "[BACK] cancel");
    view_dispatcher_switch_to_view(app->view_dispatcher, RollJamViewWidget);

    rolljam_ext_set_flux_capacitor(
        app->hw_index == HwIndex_FluxCapacitor || app->hw_index == HwIndex_Horizon);

    // Resolve the capture radio first so the jammer can pick the OTHER radio.
    rolljam_radio_open(app);

    rolljam_jammer_start(app);
    furi_delay_ms(300);

    // Show the dual-radio assignment by name; hold the "PRESS KEYFOB" prompt
    // ("Calibrating...") until the jammer-peak seed completes.
    if(app->jamming_active) {
        FURI_LOG_I(TAG, "Phase1: jammer @ %lu Hz", app->jam_frequency);
    } else {
        FURI_LOG_W(TAG, "Phase1: no jammer, capture-only");
    }
    phase1_prompted = false;
    phase1_draw(app, false);

    rolljam_capture_start(app);

    notification_message(app->notification, &sequence_blink_blue_100);

    FuriTimer* timer = furi_timer_alloc(
        phase1_timer_callback, FuriTimerTypePeriodic, app);
    furi_timer_start(timer, 10); // fast enough to catch a brief fob RSSI burst

    scene_manager_set_scene_state(
        app->scene_manager, RollJamSceneAttackPhase1, (uint32_t)timer);

    FURI_LOG_I(TAG, "Phase1: waiting for 1st keyfob press...");
}

bool rolljam_scene_attack_phase1_on_event(void* context, SceneManagerEvent event) {
    RollJamApp* app = context;

    if(event.type == SceneManagerEventTypeCustom) {
        if(event.event == RollJamEventSignalCaptured) {
            rolljam_capture_stop(app);

            if(!rolljam_signal_is_valid(&app->signal_first)) {
                FURI_LOG_W(TAG, "Phase1: false capture, restarting RX...");
                app->signal_first.size  = 0;
                app->signal_first.valid = false;
                phase1_prompted = false;
                phase1_draw(app, false); // re-seed, re-gate the prompt
                furi_delay_ms(50);
                rolljam_capture_start(app);
                return true;
            }

            // Decode-verify BEFORE cleanup quantises the timing (slot 0).
            rolljam_decode_describe(
                &app->signal_first, app->decode_info[0], sizeof(app->decode_info[0]),
                &app->decode_cnt[0], &app->decode_has_cnt[0]);

            rolljam_signal_cleanup(&app->signal_first);
            app->signal_first.valid = true;

            notification_message(app->notification, &sequence_success);
            FURI_LOG_I(TAG, "Phase1: 1st signal captured! size=%d decode=%s",
                       (int)app->signal_first.size,
                       app->decode_info[0][0] ? app->decode_info[0] : "raw");

            scene_manager_next_scene(app->scene_manager, RollJamSceneAttackPhase2);
            return true;
        }
    } else if(event.type == SceneManagerEventTypeBack) {
        FURI_LOG_I(TAG, "Phase1: cancelled");
        rolljam_capture_stop(app);
        rolljam_jammer_stop(app);
        scene_manager_search_and_switch_to_another_scene(
            app->scene_manager, RollJamSceneMenu);
        return true;
    }
    return false;
}

void rolljam_scene_attack_phase1_on_exit(void* context) {
    RollJamApp* app = context;

    FuriTimer* timer = (FuriTimer*)scene_manager_get_scene_state(
        app->scene_manager, RollJamSceneAttackPhase1);
    if(timer) {
        furi_timer_stop(timer);
        furi_timer_free(timer);
    }

    widget_reset(app->widget);
}
