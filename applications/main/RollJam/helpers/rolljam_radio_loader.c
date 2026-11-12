#include "rolljam_radio_loader.h"

#include <furi.h>
#include <furi_hal_power.h>
#include <lib/subghz/devices/cc1101_int/cc1101_int_interconnect.h>
#include "applications/drivers/subghz/cc1101_ext/cc1101_ext_interconnect.h"

#define TAG "RollJamRadioLoader"

static void rolljam_radio_loader_power_on(void) {
    uint8_t attempts = 5;
    while(--attempts > 0) {
        if(furi_hal_power_enable_otg()) {
            break;
        }
    }
    if(attempts == 0) {
        if(furi_hal_power_get_usb_voltage() < 4.5f) {
            FURI_LOG_E(
                TAG,
                "Error power otg enable. BQ2589 check otg fault = %d",
                furi_hal_power_check_otg_fault() ? 1 : 0);
        }
    }
}

static void rolljam_radio_loader_power_off(void) {
    if(furi_hal_power_is_otg_enabled()) {
        furi_hal_power_disable_otg();
    }
}

static bool rolljam_radio_loader_is_connect_external(const char* name) {
    bool is_connect = false;
    bool is_otg_enabled = furi_hal_power_is_otg_enabled();

    if(!is_otg_enabled) {
        rolljam_radio_loader_power_on();
    }

    const SubGhzDevice* device = subghz_devices_get_by_name(name);
    if(device) {
        is_connect = subghz_devices_is_connect(device);
    }

    if(!is_otg_enabled) {
        rolljam_radio_loader_power_off();
    }

    return is_connect;
}

const SubGhzDevice* rolljam_radio_loader_set(
    const SubGhzDevice* current_radio_device,
    RollJamRadioType radio_device_type) {
    const SubGhzDevice* radio_device = NULL;

    bool wants_external = (radio_device_type == RollJamRadioExternalCC1101);
    bool detected_external =
        wants_external &&
        rolljam_radio_loader_is_connect_external(SUBGHZ_DEVICE_CC1101_EXT_NAME);

    FURI_LOG_I(
        TAG,
        "wants_external=%d detected_external=%d",
        wants_external ? 1 : 0,
        detected_external ? 1 : 0);

    if(detected_external) {
        rolljam_radio_loader_power_on();
        radio_device = subghz_devices_get_by_name(SUBGHZ_DEVICE_CC1101_EXT_NAME);
        if(!radio_device || !subghz_devices_begin(radio_device)) {
            FURI_LOG_E(TAG, "External CC1101 begin() failed - falling back to internal");
            if(radio_device) {
                rolljam_radio_loader_end(radio_device);
            }
            radio_device = NULL;
        }
    }

    if(radio_device == NULL) {
        if(current_radio_device != NULL) {
            rolljam_radio_loader_end(current_radio_device);
        }
        radio_device = subghz_devices_get_by_name(SUBGHZ_DEVICE_CC1101_INT_NAME);
        FURI_LOG_I(TAG, "Using internal radio");
    }

    return radio_device;
}

bool rolljam_radio_loader_is_external(const SubGhzDevice* radio_device) {
    furi_assert(radio_device);
    return (radio_device != subghz_devices_get_by_name(SUBGHZ_DEVICE_CC1101_INT_NAME));
}

void rolljam_radio_loader_end(const SubGhzDevice* radio_device) {
    furi_assert(radio_device);
    rolljam_radio_loader_power_off();
    if(radio_device != subghz_devices_get_by_name(SUBGHZ_DEVICE_CC1101_INT_NAME)) {
        subghz_devices_end(radio_device);
    }
}
