#pragma once

#include <stdbool.h>

/* Decide whether the desktop integrity watchdog should hard-reset the device.
 *
 * The Valkyrie settings blob (Valkyrie.data) must exist once setup has been
 * completed. If it is gone from BOTH the internal and SD stores while the
 * setup-complete flag is present, that is treated as data loss / tamper and
 * the device resets so the recovery path can re-run setup.
 *
 * Exception: when a setup-finalize is in flight (the wizard has just written
 * its finalize marker and the desktop is about to create Valkyrie.data on the
 * next integrity tick), resetting would abort that creation and loop forever.
 * In that single case we must NOT reset.
 *
 * Pure function so the decision is unit-testable without the storage stack.
 */
static inline bool desktop_integrity_should_reset(
    bool int_ok, bool ext_ok, bool setup_flag, bool finalize_pending) {
    return (!int_ok) && (!ext_ok) && setup_flag && (!finalize_pending);
}
