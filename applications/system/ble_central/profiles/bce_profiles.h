#pragma once

#include <stdint.h>
#include <stdbool.h>
#include <furi_ble/central.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Data-driven recognition of a BLE peer from its advertising payload alone.
 * Pure (no furi / stack deps) so it is host-testable. The per-class action
 * menus (build_menu) live in the scene layer, keyed by BceProfileClass. */

typedef enum {
    BceClassGeneric = 0,
    BceClassSigService,
    BceClassNordicUart,
    BceClassFindMyTracker,
    BceClassCommandEndpoint,
} BceProfileClass;

typedef struct {
    const char* name;
    BceProfileClass klass;
    bool (*match)(const BleCentralAdvReport* r);
} BceProfile;

/* First table entry (specific -> generic order) whose match() is true; never
 * NULL — the trailing generic entry matches everything. */
const BceProfile* bce_profile_identify(const BleCentralAdvReport* r);

/* Convenience: the identified profile's display name. */
const char* bce_profile_name_for(const BleCentralAdvReport* r);

#ifdef __cplusplus
}
#endif
