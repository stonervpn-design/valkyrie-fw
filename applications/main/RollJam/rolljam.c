#include "rolljam.h"
#include "scenes/rolljam_scene.h"
#include "helpers/rolljam_cc1101_ext.h"
#include "helpers/rolljam_receiver.h"
#include "helpers/rolljam_cc1101_ext.h"

const uint32_t freq_values[] = {
    300000000,
    303875000,
    315000000,
    318000000,
    390000000,
    433075000,
    433920000,
    434420000,
    438900000,
    868350000,
    915000000,
};

const char* freq_names[] = {
    "300.00",
    "303.87",
    "315.00",
    "318.00",
    "390.00",
    "433.07",
    "433.92",
    "434.42",
    "438.90",
    "868.35",
    "915.00",
};

const char* mod_names[] = {
    "AM 650",
    "AM 270",
    "FM 238",
    "FM 476",
};

const uint32_t jam_offset_values[] = {
    100000,
    150000,
    200000,
    300000,
    500000,
    700000,
    1000000,
};

const char* jam_offset_names[] = {
    "100 kHz",
    "150 kHz",
    "200 kHz",
    "300 kHz",
    "500 kHz",
    "700 kHz",
    "1000 kHz",
};

const char* hw_names[] = {
    "CC1101",
    "BFFB v2",
    "Pingequa",
    "AIO v1.4",
    "Flux Cap",
    "Horizon",
};

const char* ext_pa_names[] = {
    "Auto",
    "On",
    "Off",
};

// Default PA (TX_EN on PC3) per board. The E07-433M20S PA/LNA modules (Flux
// Capacitor, Horizon 433 Pro) and the Pingequa high-gain boards key their PA via
// PC3 driven high on TX; driving PC3 on a board that doesn't use it is harmless.
static const bool hw_default_pa[HwIndex_COUNT] = {
    [HwIndex_CC1101]        = false,
    [HwIndex_BFFB]          = false,
    [HwIndex_Pingequa]      = true,
    [HwIndex_AIO]           = false,
    [HwIndex_FluxCapacitor] = true,
    [HwIndex_Horizon]       = true,
};

bool rolljam_pa_enabled(HwIndex hw, ExtPaIndex pa) {
    if(pa == ExtPa_On) return true;
    if(pa == ExtPa_Off) return false;
    if((unsigned)hw >= (unsigned)HwIndex_COUNT) return false;
    return hw_default_pa[hw];
}

const char* attack_mode_names[] = {
    "RollJam",
    "RollingPWN",
    "RollBack",
};

const char* rb_order_names[] = {
    "Forward",
    "Reverse",
};

const uint8_t rb_repeat_values[] = {1, 2, 3, 4, 5};

const char* rb_repeat_names[] = {
    "1",
    "2",
    "3",
    "4",
    "5",
};

const char* cap_radio_names[] = {
    "Internal",
    "External",
};

const uint8_t pwn_count_values[] = {2, 3, 4, 5};

const char* pwn_count_names[] = {
    "2",
    "3",
    "4",
    "5",
};

const uint8_t burst_values[] = {1, 2, 3, 4, 5};

const char* burst_names[] = {
    "1x",
    "2x",
    "3x",
    "4x",
    "5x",
};

const uint32_t gap_values[] = {10, 20, 40, 60, 100, 150};

const char* gap_names[] = {
    "10ms",
    "20ms",
    "40ms",
    "60ms",
    "100ms",
    "150ms",
};

const char* cont_names[] = {
    "Off",
    "On",
};

void (*const rolljam_scene_on_enter_handlers[])(void*) = {
    rolljam_scene_menu_on_enter,
    rolljam_scene_attack_phase1_on_enter,
    rolljam_scene_attack_phase2_on_enter,
    rolljam_scene_attack_phase3_on_enter,
    rolljam_scene_result_on_enter,
    rolljam_scene_rollingpwn_capture_on_enter,
    rolljam_scene_rollingpwn_replay_on_enter,
    rolljam_scene_rollback_capture_on_enter,
    rolljam_scene_rollback_replay_on_enter,
    rolljam_scene_continuous_on_enter,
};

bool (*const rolljam_scene_on_event_handlers[])(void*, SceneManagerEvent) = {
    rolljam_scene_menu_on_event,
    rolljam_scene_attack_phase1_on_event,
    rolljam_scene_attack_phase2_on_event,
    rolljam_scene_attack_phase3_on_event,
    rolljam_scene_result_on_event,
    rolljam_scene_rollingpwn_capture_on_event,
    rolljam_scene_rollingpwn_replay_on_event,
    rolljam_scene_rollback_capture_on_event,
    rolljam_scene_rollback_replay_on_event,
    rolljam_scene_continuous_on_event,
};

void (*const rolljam_scene_on_exit_handlers[])(void*) = {
    rolljam_scene_menu_on_exit,
    rolljam_scene_attack_phase1_on_exit,
    rolljam_scene_attack_phase2_on_exit,
    rolljam_scene_attack_phase3_on_exit,
    rolljam_scene_result_on_exit,
    rolljam_scene_rollingpwn_capture_on_exit,
    rolljam_scene_rollingpwn_replay_on_exit,
    rolljam_scene_rollback_capture_on_exit,
    rolljam_scene_rollback_replay_on_exit,
    rolljam_scene_continuous_on_exit,
};

const SceneManagerHandlers rolljam_scene_handlers = {
    .on_enter_handlers = rolljam_scene_on_enter_handlers,
    .on_event_handlers = rolljam_scene_on_event_handlers,
    .on_exit_handlers = rolljam_scene_on_exit_handlers,
    .scene_num = RollJamSceneCount,
};

static bool rolljam_navigation_callback(void* context) {
    RollJamApp* app = context;
    return scene_manager_handle_back_event(app->scene_manager);
}

static bool rolljam_custom_event_callback(void* context, uint32_t event) {
    RollJamApp* app = context;
    return scene_manager_handle_custom_event(app->scene_manager, event);
}

static RollJamApp* rolljam_app_alloc(void) {
    RollJamApp* app = malloc(sizeof(RollJamApp));
    memset(app, 0, sizeof(RollJamApp));

    app->freq_index = FreqIndex_433_92;
    app->frequency = freq_values[FreqIndex_433_92];
    app->mod_index = ModIndex_AM650;
    app->jam_offset_index = JamOffIndex_700k;
    app->jam_offset_hz = jam_offset_values[JamOffIndex_700k];
    app->hw_index = HwIndex_CC1101;
    app->ext_pa_index = ExtPa_Auto;
    app->attack_mode = AttackMode_RollJam;
    app->cap_radio_index = CapRadio_Internal;
    app->pwn_count_index = PwnCountIndex_3;
    app->pwn_target = pwn_count_values[PwnCountIndex_3];
    app->pwn_captured = 0;
    app->rb_order_index = RBOrder_Forward;
    app->rb_repeat_index = RBRepeat_2;
    app->burst_index = BurstIndex_3;
    app->tx_burst = burst_values[BurstIndex_3];
    app->gap_index = GapIndex_40;
    app->tx_gap_ms = gap_values[GapIndex_40];
    app->cont_index = ContIndex_Off;
    app->rb_hold_slot = 0;
    app->radio_device = NULL;

    app->pwn_seq = malloc(sizeof(RawSignal) * ROLLJAM_PWN_MAX);
    furi_check(app->pwn_seq);
    memset(app->pwn_seq, 0, sizeof(RawSignal) * ROLLJAM_PWN_MAX);

    app->gui = furi_record_open(RECORD_GUI);
    app->notification = furi_record_open(RECORD_NOTIFICATION);
    app->storage = furi_record_open(RECORD_STORAGE);

    app->scene_manager = scene_manager_alloc(&rolljam_scene_handlers, app);

    app->view_dispatcher = view_dispatcher_alloc();
    view_dispatcher_set_event_callback_context(app->view_dispatcher, app);
    view_dispatcher_set_custom_event_callback(
        app->view_dispatcher, rolljam_custom_event_callback);
    view_dispatcher_set_navigation_event_callback(
        app->view_dispatcher, rolljam_navigation_callback);
    view_dispatcher_attach_to_gui(
        app->view_dispatcher, app->gui, ViewDispatcherTypeFullscreen);

    app->var_item_list = variable_item_list_alloc();
    view_dispatcher_add_view(
        app->view_dispatcher,
        RollJamViewVarItemList,
        variable_item_list_get_view(app->var_item_list));

    app->widget = widget_alloc();
    view_dispatcher_add_view(
        app->view_dispatcher,
        RollJamViewWidget,
        widget_get_view(app->widget));

    app->dialog_ex = dialog_ex_alloc();
    view_dispatcher_add_view(
        app->view_dispatcher,
        RollJamViewDialogEx,
        dialog_ex_get_view(app->dialog_ex));

    app->popup = popup_alloc();
    view_dispatcher_add_view(
        app->view_dispatcher,
        RollJamViewPopup,
        popup_get_view(app->popup));

    return app;
}

static void rolljam_app_free(RollJamApp* app) {
    if(app->jamming_active) {
        rolljam_jammer_stop(app);
    }
    if(app->raw_capture_active) {
        rolljam_capture_stop(app);
    }
    rolljam_radio_close(app);

    if(app->pwn_seq) {
        free(app->pwn_seq);
        app->pwn_seq = NULL;
    }

    view_dispatcher_remove_view(app->view_dispatcher, RollJamViewVarItemList);
    variable_item_list_free(app->var_item_list);

    view_dispatcher_remove_view(app->view_dispatcher, RollJamViewWidget);
    widget_free(app->widget);

    view_dispatcher_remove_view(app->view_dispatcher, RollJamViewDialogEx);
    dialog_ex_free(app->dialog_ex);

    view_dispatcher_remove_view(app->view_dispatcher, RollJamViewPopup);
    popup_free(app->popup);

    scene_manager_free(app->scene_manager);
    view_dispatcher_free(app->view_dispatcher);

    furi_record_close(RECORD_GUI);
    furi_record_close(RECORD_NOTIFICATION);
    furi_record_close(RECORD_STORAGE);

    free(app);
}

int32_t rolljam_app(void* p) {
    UNUSED(p);

    RollJamApp* app = rolljam_app_alloc();

    // Radio device registry: lets capture/replay run on internal OR external CC1101.
    subghz_devices_init();

    FURI_LOG_I(TAG, "=== RollJam Started ===");

    scene_manager_next_scene(app->scene_manager, RollJamSceneMenu);
    view_dispatcher_run(app->view_dispatcher);

    rolljam_app_free(app);

    subghz_devices_deinit();

    FURI_LOG_I(TAG, "=== RollJam Stopped ===");
    return 0;
}
