#pragma once

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "bce_vulnscan.h" /* BceVulnSeverity */

#ifdef __cplusplus
extern "C" {
#endif

/* Pure, offline matcher of a peer's observable identity/structure against a
 * curated table of real, public BLE advisories (SweynTooth family) plus the
 * structural firmware-overwrite / RCE class (writable OTA/DFU). furi-free and
 * host-testable.
 *
 * A match means the device's identity matches a published advisory -- it is a
 * lead to VERIFY (chipset/SDK/firmware version), never proof of exploitability.
 * The table holds only real, verifiable entries; it never fabricates CVEs. */

typedef struct {
    const char* id; /* advisory id, e.g. "SweynTooth CVE-2019-19194" */
    BceVulnSeverity sev;
    const char* desc; /* what it is + the "verify" caveat */
} BceCveMatch;

/* Matches the given device facts against the advisory table. Strings may be
 * NULL/empty. Returns the number of matches written to out (capped at max). */
size_t bce_cve_match(
    const char* manufacturer,
    const char* model,
    const char* firmware,
    bool has_dfu_service,
    bool dfu_writable,
    BceCveMatch* out,
    size_t max);

#ifdef __cplusplus
}
#endif
