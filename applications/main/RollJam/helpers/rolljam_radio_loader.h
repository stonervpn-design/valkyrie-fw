#pragma once

#include <lib/subghz/devices/devices.h>

typedef enum {
    RollJamRadioInternal,
    RollJamRadioExternalCC1101,
} RollJamRadioType;

/* Resolve + begin a radio device. For external it powers OTG and begins the
   cc1101_ext device, falling back to internal if the external chip is absent.
   Returns the internal device when internal is requested or external fails. */
const SubGhzDevice* rolljam_radio_loader_set(
    const SubGhzDevice* current_radio_device,
    RollJamRadioType radio_device_type);

bool rolljam_radio_loader_is_external(const SubGhzDevice* radio_device);

void rolljam_radio_loader_end(const SubGhzDevice* radio_device);
