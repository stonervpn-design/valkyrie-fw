// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "valkyriedeflock_app.h"

#ifdef __cplusplus
extern "C" {
#endif

void valkyriedeflock_send_probe(ValkyrieDeFlockApp* app);
void valkyriedeflock_check_drain(ValkyrieDeFlockApp* app);
void valkyriedeflock_scan_pump(ValkyrieDeFlockApp* app);
void valkyriedeflock_scan_drain(ValkyrieDeFlockApp* app);

#ifdef __cplusplus
}
#endif
