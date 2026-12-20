#pragma once

#include "../rolljam.h"

void rolljam_ext_gpio_init(void);
// Enable the module's MCU-controlled PA (TX_EN on PC3). Set for modules that
// bring the E07-433M20S TX_EN line out to the Flipper (Flux Capacitor, Horizon
// 433 Pro). Modules that auto-switch their PA ignore PC3 harmlessly.
void rolljam_ext_set_flux_capacitor(bool enabled);
// Drive the PA (TX_EN/PC3) high for an external-radio TX burst, low after.
// No-op unless an amp-capable module was selected via the setter above.
// Used by the replay path (jam path drives PC3 directly in its own thread).
void rolljam_ext_amp_tx(bool on);
void rolljam_ext_gpio_deinit(void);

// Dispatches to the external bit-bang jammer (capture=Internal) or the internal
// furi_hal_subghz jammer (capture=External), so jam and capture never share a chip.
void rolljam_jammer_start(RollJamApp* app);
void rolljam_jammer_stop(RollJamApp* app);

// Internal-radio noise jammer (used when the external CC1101 is busy capturing).
void rolljam_int_jammer_start(RollJamApp* app);
void rolljam_int_jammer_stop(RollJamApp* app);
