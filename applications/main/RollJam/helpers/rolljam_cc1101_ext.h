#pragma once

#include "../rolljam.h"

void rolljam_ext_gpio_init(void);
void rolljam_ext_set_flux_capacitor(bool enabled);
void rolljam_ext_gpio_deinit(void);

// Dispatches to the external bit-bang jammer (capture=Internal) or the internal
// furi_hal_subghz jammer (capture=External), so jam and capture never share a chip.
void rolljam_jammer_start(RollJamApp* app);
void rolljam_jammer_stop(RollJamApp* app);

// Internal-radio noise jammer (used when the external CC1101 is busy capturing).
void rolljam_int_jammer_start(RollJamApp* app);
void rolljam_int_jammer_stop(RollJamApp* app);
