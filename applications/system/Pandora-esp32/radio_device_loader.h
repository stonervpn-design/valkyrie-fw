// radio_device_loader.h — auto-detecting CC1101 selector.
// Returns the external CC1101 when it is physically connected, otherwise the
// internal radio. Shared, app-agnostic copy (no app-specific includes).
#pragma once

#include <lib/subghz/devices/devices.h>

#define SUBGHZ_DEVICE_CC1101_INT_NAME "cc1101_int"
#define SUBGHZ_DEVICE_CC1101_EXT_NAME "cc1101_ext"

/** SubGhzRadioDeviceType */
typedef enum {
    SubGhzRadioDeviceTypeInternal,
    SubGhzRadioDeviceTypeExternalCC1101,
} SubGhzRadioDeviceType;

/** Select a radio device, auto-detecting the external CC1101.
 * Pass SubGhzRadioDeviceTypeExternalCC1101 to prefer the external module when
 * it is connected; it transparently falls back to the internal radio when it
 * is not. Call subghz_devices_init() once before using, and pair every call
 * that begins a device with radio_device_loader_end(). Returns NULL only if
 * even the internal device is unavailable. */
const SubGhzDevice* radio_device_loader_set(
    const SubGhzDevice* current_radio_device,
    SubGhzRadioDeviceType radio_device_type);

/** True if the named external device answers on the bus (powers OTG to probe,
 * restoring the previous OTG state afterwards). */
bool radio_device_loader_is_connect_external(const char* name);

/** True if radio_device is the external CC1101 (not the internal one). */
bool radio_device_loader_is_external(const SubGhzDevice* radio_device);

/** End an external device and drop the OTG power the loader raised. Safe to
 * call with the internal device (no-op cleanup). */
void radio_device_loader_end(const SubGhzDevice* radio_device);
