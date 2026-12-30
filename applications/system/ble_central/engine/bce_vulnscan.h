#pragma once

#include "bce_model.h"
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Pure, furi-free security read-out of an already-enumerated BLE peer. Reasons
 * from GATT structure + permissions + the (Just Works, unpaired) link, not a CVE
 * database. Host-unit-testable. */

typedef struct {
    uint8_t addr_type; /* 0 = public (trackable), 1 = random */
    bool has_name;
    bool has_appearance;
} BceLinkFacts;

typedef enum {
    BceVulnInfo = 0,
    BceVulnLow,
    BceVulnMed,
    BceVulnHigh,
} BceVulnSeverity;

typedef struct {
    BceVulnSeverity sev;
    uint16_t handle; /* 0 = device/link-level finding */
    char text[64]; /* the finding (what) */
    const char* detail; /* static one-line "why it matters" (never NULL) */
} BceVulnFinding;

/* Fills up to `max` findings (sorted High -> Info) and returns how many were
 * written. Never writes past `max`; internally capped so a huge tree can't
 * overflow. */
size_t bce_vulnscan_run(const BceDevice* dev, BceLinkFacts lf, BceVulnFinding* out, size_t max);

#ifdef __cplusplus
}
#endif
