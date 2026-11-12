#include "../subghz_i.h"

enum SubGhzSceneReceiverDualConfigIndex {
    SubGhzSceneReceiverDualConfigIndexIntFrequency,
    SubGhzSceneReceiverDualConfigIndexIntModulation,
    SubGhzSceneReceiverDualConfigIndexExtFrequency,
    SubGhzSceneReceiverDualConfigIndexExtModulation,
};

static uint8_t subghz_scene_receiver_dual_config_frequency_index(SubGhzSetting* setting, uint32_t frequency) {
    for(size_t i = 0; i < subghz_setting_get_frequency_count(setting); i++) {
        if(subghz_setting_get_frequency(setting, i) == frequency) return (uint8_t)i;
    }
    return (uint8_t)subghz_setting_get_frequency_default_index(setting);
}

static void subghz_scene_receiver_dual_config_frequency_text(VariableItem* item, uint32_t frequency) {
    char text[10];
    snprintf(
        text,
        sizeof(text),
        "%lu.%02lu",
        frequency / 1000000 % 1000,
        frequency / 10000 % 100);
    variable_item_set_current_value_text(item, text);
}

static void subghz_scene_receiver_dual_config_set_frequency(VariableItem* item, uint32_t* target) {
    SubGhz* subghz = variable_item_get_context(item);
    SubGhzSetting* setting = subghz_txrx_get_setting(subghz->txrx);
    *target = subghz_setting_get_frequency(setting, variable_item_get_current_value_index(item));
    subghz_scene_receiver_dual_config_frequency_text(item, *target);
}

static void subghz_scene_receiver_dual_config_set_modulation(VariableItem* item, uint32_t* target) {
    SubGhz* subghz = variable_item_get_context(item);
    SubGhzSetting* setting = subghz_txrx_get_setting(subghz->txrx);
    *target = variable_item_get_current_value_index(item);
    variable_item_set_current_value_text(item, subghz_setting_get_preset_name(setting, *target));
}

static void subghz_scene_receiver_dual_config_int_frequency(VariableItem* item) {
    SubGhz* subghz = variable_item_get_context(item);
    subghz_scene_receiver_dual_config_set_frequency(item, &subghz->last_settings->dual_int_frequency);
}

static void subghz_scene_receiver_dual_config_int_modulation(VariableItem* item) {
    SubGhz* subghz = variable_item_get_context(item);
    subghz_scene_receiver_dual_config_set_modulation(item, &subghz->last_settings->dual_int_preset_index);
}

static void subghz_scene_receiver_dual_config_ext_frequency(VariableItem* item) {
    SubGhz* subghz = variable_item_get_context(item);
    subghz_scene_receiver_dual_config_set_frequency(item, &subghz->last_settings->dual_ext_frequency);
}

static void subghz_scene_receiver_dual_config_ext_modulation(VariableItem* item) {
    SubGhz* subghz = variable_item_get_context(item);
    subghz_scene_receiver_dual_config_set_modulation(item, &subghz->last_settings->dual_ext_preset_index);
}

static void subghz_scene_receiver_dual_config_add_frequency(
    SubGhz* subghz,
    const char* label,
    uint32_t frequency,
    VariableItemChangeCallback callback) {
    SubGhzSetting* setting = subghz_txrx_get_setting(subghz->txrx);
    VariableItem* item = variable_item_list_add(
        subghz->variable_item_list,
        label,
        subghz_setting_get_frequency_count(setting),
        callback,
        subghz);
    const uint8_t index = subghz_scene_receiver_dual_config_frequency_index(setting, frequency);
    variable_item_set_current_value_index(item, index);
    subghz_scene_receiver_dual_config_frequency_text(item, subghz_setting_get_frequency(setting, index));
}

static void subghz_scene_receiver_dual_config_add_modulation(
    SubGhz* subghz,
    const char* label,
    uint32_t preset_index,
    VariableItemChangeCallback callback) {
    SubGhzSetting* setting = subghz_txrx_get_setting(subghz->txrx);
    const size_t count = subghz_setting_get_preset_count(setting);
    VariableItem* item = variable_item_list_add(
        subghz->variable_item_list, label, count, callback, subghz);
    const uint8_t index = preset_index < count ? (uint8_t)preset_index : 0;
    variable_item_set_current_value_index(item, index);
    variable_item_set_current_value_text(item, subghz_setting_get_preset_name(setting, index));
}

void subghz_scene_receiver_dual_config_on_enter(void* context) {
    SubGhz* subghz = context;
    SubGhzLastSettings* last = subghz->last_settings;

    subghz_scene_receiver_dual_config_add_frequency(
        subghz, "Int Frequency", last->dual_int_frequency, subghz_scene_receiver_dual_config_int_frequency);
    subghz_scene_receiver_dual_config_add_modulation(
        subghz, "Int Modulation", last->dual_int_preset_index, subghz_scene_receiver_dual_config_int_modulation);
    subghz_scene_receiver_dual_config_add_frequency(
        subghz, "Ext Frequency", last->dual_ext_frequency, subghz_scene_receiver_dual_config_ext_frequency);
    subghz_scene_receiver_dual_config_add_modulation(
        subghz, "Ext Modulation", last->dual_ext_preset_index, subghz_scene_receiver_dual_config_ext_modulation);

    view_dispatcher_switch_to_view(subghz->view_dispatcher, SubGhzViewIdVariableItemList);
}

bool subghz_scene_receiver_dual_config_on_event(void* context, SceneManagerEvent event) {
    UNUSED(context);
    UNUSED(event);
    return false;
}

void subghz_scene_receiver_dual_config_on_exit(void* context) {
    SubGhz* subghz = context;
    subghz_save_all(subghz);
    variable_item_list_set_selected_item(subghz->variable_item_list, 0);
    variable_item_list_reset(subghz->variable_item_list);
}
