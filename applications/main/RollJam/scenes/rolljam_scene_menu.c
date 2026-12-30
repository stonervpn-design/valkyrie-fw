#include "rolljam_scene.h"
#include "../helpers/rolljam_receiver.h"
#include <dialogs/dialogs.h>

#define ROLLJAM_MENU_START_INDEX 13
#define ROLLJAM_MENU_LOAD_INDEX  14

// Browse /ext/subghz for a .sub and load it as a RollBack sequence.
static bool rolljam_rb_browse_and_load(RollJamApp* app) {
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

static uint8_t get_min_offset_index(uint8_t mod_index) {
    if(mod_index == ModIndex_AM270) return JamOffIndex_1000k;
    return JamOffIndex_300k;
}

static void enforce_min_offset(RollJamApp* app, VariableItem* offset_item) {
    uint8_t min_idx = get_min_offset_index(app->mod_index);
    if(app->jam_offset_index < min_idx) {
        app->jam_offset_index = min_idx;
        app->jam_offset_hz    = jam_offset_values[min_idx];
        if(offset_item) {
            variable_item_set_current_value_index(offset_item, min_idx);
            variable_item_set_current_value_text(offset_item, jam_offset_names[min_idx]);
        }
        FURI_LOG_I(TAG, "Menu: offset ajustado a %s para AM270",
                   jam_offset_names[min_idx]);
    }
}

static VariableItem* s_offset_item = NULL;
static VariableItem* s_pwn_item = NULL;

static void menu_freq_changed(VariableItem* item) {
    RollJamApp* app = variable_item_get_context(item);
    uint8_t index = variable_item_get_current_value_index(item);
    app->freq_index = index;
    app->frequency  = freq_values[index];
    variable_item_set_current_value_text(item, freq_names[index]);
}

static void menu_mod_changed(VariableItem* item) {
    RollJamApp* app = variable_item_get_context(item);
    uint8_t index = variable_item_get_current_value_index(item);
    app->mod_index = index;
    variable_item_set_current_value_text(item, mod_names[index]);

    enforce_min_offset(app, s_offset_item);
}

static void menu_jam_offset_changed(VariableItem* item) {
    RollJamApp* app = variable_item_get_context(item);
    uint8_t index = variable_item_get_current_value_index(item);

    uint8_t min_idx = get_min_offset_index(app->mod_index);
    if(index < min_idx) {
        index = min_idx;
        variable_item_set_current_value_index(item, index);
    }

    app->jam_offset_index = index;
    app->jam_offset_hz    = jam_offset_values[index];
    variable_item_set_current_value_text(item, jam_offset_names[index]);
}

static void menu_hw_changed(VariableItem* item) {
    RollJamApp* app = variable_item_get_context(item);
    uint8_t index = variable_item_get_current_value_index(item);
    app->hw_index = index;
    variable_item_set_current_value_text(item, hw_names[index]);
}

static void menu_ext_pa_changed(VariableItem* item) {
    RollJamApp* app = variable_item_get_context(item);
    uint8_t index = variable_item_get_current_value_index(item);
    app->ext_pa_index = index;
    variable_item_set_current_value_text(item, ext_pa_names[index]);
}

static void menu_attack_changed(VariableItem* item) {
    RollJamApp* app = variable_item_get_context(item);
    uint8_t index = variable_item_get_current_value_index(item);
    app->attack_mode = index;
    variable_item_set_current_value_text(item, attack_mode_names[index]);

    // RollBack's canonical capture count is 2 (USENIX'22); nudge the shared
    // PWN Codes selector to 2 when the user switches into RollBack.
    if(index == AttackMode_RollBack && s_pwn_item) {
        app->pwn_count_index = PwnCountIndex_2;
        app->pwn_target = pwn_count_values[PwnCountIndex_2];
        variable_item_set_current_value_index(s_pwn_item, PwnCountIndex_2);
        variable_item_set_current_value_text(s_pwn_item, pwn_count_names[PwnCountIndex_2]);
    }
}

static void menu_rb_order_changed(VariableItem* item) {
    RollJamApp* app = variable_item_get_context(item);
    uint8_t index = variable_item_get_current_value_index(item);
    app->rb_order_index = index;
    variable_item_set_current_value_text(item, rb_order_names[index]);
}

static void menu_rb_repeat_changed(VariableItem* item) {
    RollJamApp* app = variable_item_get_context(item);
    uint8_t index = variable_item_get_current_value_index(item);
    app->rb_repeat_index = index;
    variable_item_set_current_value_text(item, rb_repeat_names[index]);
}

static void menu_capture_changed(VariableItem* item) {
    RollJamApp* app = variable_item_get_context(item);
    uint8_t index = variable_item_get_current_value_index(item);
    app->cap_radio_index = index;
    variable_item_set_current_value_text(item, cap_radio_names[index]);
}

static void menu_pwn_count_changed(VariableItem* item) {
    RollJamApp* app = variable_item_get_context(item);
    uint8_t index = variable_item_get_current_value_index(item);
    app->pwn_count_index = index;
    app->pwn_target = pwn_count_values[index];
    variable_item_set_current_value_text(item, pwn_count_names[index]);
}

static void menu_burst_changed(VariableItem* item) {
    RollJamApp* app = variable_item_get_context(item);
    uint8_t index = variable_item_get_current_value_index(item);
    app->burst_index = index;
    app->tx_burst = burst_values[index];
    variable_item_set_current_value_text(item, burst_names[index]);
}

static void menu_gap_changed(VariableItem* item) {
    RollJamApp* app = variable_item_get_context(item);
    uint8_t index = variable_item_get_current_value_index(item);
    app->gap_index = index;
    app->tx_gap_ms = gap_values[index];
    variable_item_set_current_value_text(item, gap_names[index]);
}

static void menu_cont_changed(VariableItem* item) {
    RollJamApp* app = variable_item_get_context(item);
    uint8_t index = variable_item_get_current_value_index(item);
    app->cont_index = index;
    variable_item_set_current_value_text(item, cont_names[index]);
}

static void menu_enter_callback(void* context, uint32_t index) {
    RollJamApp* app = context;
    if(index == ROLLJAM_MENU_START_INDEX) {
        view_dispatcher_send_custom_event(
            app->view_dispatcher, RollJamEventStartAttack);
    } else if(index == ROLLJAM_MENU_LOAD_INDEX) {
        view_dispatcher_send_custom_event(app->view_dispatcher, RollJamEventLoad);
    }
}

void rolljam_scene_menu_on_enter(void* context) {
    RollJamApp* app = context;

    // Returning to the menu always ends any attack: release the radio (and OTG).
    rolljam_radio_close(app);

    variable_item_list_reset(app->var_item_list);

    VariableItem* freq_item = variable_item_list_add(
        app->var_item_list,
        "Frequency",
        FreqIndex_COUNT,
        menu_freq_changed,
        app);
    variable_item_set_current_value_index(freq_item, app->freq_index);
    variable_item_set_current_value_text(freq_item, freq_names[app->freq_index]);

    VariableItem* mod_item = variable_item_list_add(
        app->var_item_list,
        "Modulation",
        ModIndex_COUNT,
        menu_mod_changed,
        app);
    variable_item_set_current_value_index(mod_item, app->mod_index);
    variable_item_set_current_value_text(mod_item, mod_names[app->mod_index]);

    VariableItem* attack_item = variable_item_list_add(
        app->var_item_list,
        "Attack",
        AttackMode_COUNT,
        menu_attack_changed,
        app);
    variable_item_set_current_value_index(attack_item, app->attack_mode);
    variable_item_set_current_value_text(attack_item, attack_mode_names[app->attack_mode]);

    VariableItem* capture_item = variable_item_list_add(
        app->var_item_list,
        "Capture",
        CapRadio_COUNT,
        menu_capture_changed,
        app);
    variable_item_set_current_value_index(capture_item, app->cap_radio_index);
    variable_item_set_current_value_text(capture_item, cap_radio_names[app->cap_radio_index]);

    VariableItem* offset_item = variable_item_list_add(
        app->var_item_list,
        "Jam Offset",
        JamOffIndex_COUNT,
        menu_jam_offset_changed,
        app);

    s_offset_item = offset_item;
    enforce_min_offset(app, offset_item);

    variable_item_set_current_value_index(offset_item, app->jam_offset_index);
    variable_item_set_current_value_text(offset_item, jam_offset_names[app->jam_offset_index]);

    VariableItem* pwn_item = variable_item_list_add(
        app->var_item_list,
        "PWN Codes",
        PwnCountIndex_COUNT,
        menu_pwn_count_changed,
        app);
    variable_item_set_current_value_index(pwn_item, app->pwn_count_index);
    variable_item_set_current_value_text(pwn_item, pwn_count_names[app->pwn_count_index]);
    s_pwn_item = pwn_item;

    // RollBack-only tuning (harmless/ignored for RollJam + RollingPWN).
    VariableItem* order_item = variable_item_list_add(
        app->var_item_list,
        "Order",
        RBOrder_COUNT,
        menu_rb_order_changed,
        app);
    variable_item_set_current_value_index(order_item, app->rb_order_index);
    variable_item_set_current_value_text(order_item, rb_order_names[app->rb_order_index]);

    VariableItem* repeat_item = variable_item_list_add(
        app->var_item_list,
        "Repeat",
        RBRepeat_COUNT,
        menu_rb_repeat_changed,
        app);
    variable_item_set_current_value_index(repeat_item, app->rb_repeat_index);
    variable_item_set_current_value_text(repeat_item, rb_repeat_names[app->rb_repeat_index]);

    // Per-code TX burst (all modes): how many times each code is re-sent.
    VariableItem* burst_item = variable_item_list_add(
        app->var_item_list,
        "Burst",
        BurstIndex_COUNT,
        menu_burst_changed,
        app);
    variable_item_set_current_value_index(burst_item, app->burst_index);
    variable_item_set_current_value_text(burst_item, burst_names[app->burst_index]);

    // Inter-code replay gap (RollingPWN / RollBack sequence spacing).
    VariableItem* gap_item = variable_item_list_add(
        app->var_item_list,
        "Gap",
        GapIndex_COUNT,
        menu_gap_changed,
        app);
    variable_item_set_current_value_index(gap_item, app->gap_index);
    variable_item_set_current_value_text(gap_item, gap_names[app->gap_index]);

    // Continuous RollJam (classic mode only; ignored by RollingPWN / RollBack).
    VariableItem* cont_item = variable_item_list_add(
        app->var_item_list,
        "Continuous",
        ContIndex_COUNT,
        menu_cont_changed,
        app);
    variable_item_set_current_value_index(cont_item, app->cont_index);
    variable_item_set_current_value_text(cont_item, cont_names[app->cont_index]);

    VariableItem* hw_item = variable_item_list_add(
        app->var_item_list,
        "Hardware",
        HwIndex_COUNT,
        menu_hw_changed,
        app);
    variable_item_set_current_value_index(hw_item, app->hw_index);
    variable_item_set_current_value_text(hw_item, hw_names[app->hw_index]);

    // External module PA (TX_EN on PC3). Auto uses the board default; On/Off force
    // it so any amp-capable CC1101 module keys its PA on jam + replay.
    VariableItem* ext_pa_item = variable_item_list_add(
        app->var_item_list,
        "Ext PA",
        ExtPa_COUNT,
        menu_ext_pa_changed,
        app);
    variable_item_set_current_value_index(ext_pa_item, app->ext_pa_index);
    variable_item_set_current_value_text(ext_pa_item, ext_pa_names[app->ext_pa_index]);

    variable_item_list_add(
        app->var_item_list,
        ">> START ATTACK <<",
        0,
        NULL,
        app);

    variable_item_list_add(
        app->var_item_list,
        "Load RB seq",
        0,
        NULL,
        app);

    variable_item_list_set_enter_callback(
        app->var_item_list, menu_enter_callback, app);

    view_dispatcher_switch_to_view(
        app->view_dispatcher, RollJamViewVarItemList);
}

bool rolljam_scene_menu_on_event(void* context, SceneManagerEvent event) {
    RollJamApp* app = context;

    if(event.type == SceneManagerEventTypeCustom) {
        if(event.event == RollJamEventStartAttack) {
            enforce_min_offset(app, NULL);

            if(app->attack_mode == AttackMode_RollingPwn) {
                for(uint8_t i = 0; i < ROLLJAM_PWN_MAX; i++) {
                    memset(&app->pwn_seq[i], 0, sizeof(RawSignal));
                }
                app->pwn_captured = 0;
                app->pwn_target = pwn_count_values[app->pwn_count_index];
                scene_manager_next_scene(
                    app->scene_manager, RollJamSceneRollingPwnCapture);
                return true;
            }

            if(app->attack_mode == AttackMode_RollBack) {
                for(uint8_t i = 0; i < ROLLJAM_PWN_MAX; i++) {
                    memset(&app->pwn_seq[i], 0, sizeof(RawSignal));
                }
                app->pwn_captured = 0;
                app->pwn_target = pwn_count_values[app->pwn_count_index];
                app->rb_hold_slot = 0;
                scene_manager_next_scene(
                    app->scene_manager, RollJamSceneRollBackCapture);
                return true;
            }

            memset(&app->signal_first,  0, sizeof(RawSignal));
            memset(&app->signal_second, 0, sizeof(RawSignal));

            scene_manager_next_scene(
                app->scene_manager, RollJamSceneAttackPhase1);
            return true;
        } else if(event.event == RollJamEventLoad) {
            if(rolljam_rb_browse_and_load(app)) {
                app->attack_mode = AttackMode_RollBack;
                scene_manager_next_scene(app->scene_manager, RollJamSceneRollBackReplay);
            }
            return true;
        }
    }
    return false;
}

void rolljam_scene_menu_on_exit(void* context) {
    RollJamApp* app = context;
    s_offset_item = NULL;
    s_pwn_item = NULL;
    variable_item_list_reset(app->var_item_list);
}
