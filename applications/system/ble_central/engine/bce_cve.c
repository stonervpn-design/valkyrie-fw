#include "bce_cve.h"
#include <string.h>
#include <ctype.h>

/* case-insensitive substring; both args may be NULL */
static bool ci_contains(const char* hay, const char* needle) {
    if(!hay || !needle || !*needle) return false;
    size_t nl = strlen(needle);
    for(const char* p = hay; *p; p++) {
        size_t i = 0;
        while(i < nl && p[i] && tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i]))
            i++;
        if(i == nl) return true;
    }
    return false;
}

/* matches if `needle` appears in manufacturer OR model (case-insensitive) */
static bool id_has(const char* mfr, const char* model, const char* needle) {
    return ci_contains(mfr, needle) || ci_contains(model, needle);
}

typedef struct {
    const char* needle; /* chip/vendor identifier seen in DIS */
    const char* id; /* advisory id */
    const char* desc;
} CveSig;

/* SweynTooth family (Garbelini et al., 2020; ICS-ALERT-20-063-01). Entries key
 * on the affected SoC/vendor as it appears in Device Information strings. Each
 * is a lead to verify against the device's actual SDK/firmware version. */
static const CveSig kSigs[] = {
    {"CC2640",
     "SweynTooth CVE-2019-17520/19195 (TI CC2640R2)",
     "TI BLE-STACK SoC in SweynTooth; verify SDK version predates the fix."},
    {"CC2540",
     "SweynTooth CVE-2019-19195 (TI CC2540)",
     "TI CC2540 SDK in SweynTooth; verify SDK version."},
    {"TLSR",
     "SweynTooth CVE-2019-19194/19196 (Telink)",
     "Telink SoC; Zero-LTK (security bypass) + Key-Size overflow. Verify SDK."},
    {"Telink",
     "SweynTooth CVE-2019-19194/19196 (Telink)",
     "Telink BLE SDK; Zero-LTK security bypass possible. Verify SDK version."},
    {"DA1458",
     "SweynTooth CVE-2019-17517 (Dialog DA14580)",
     "Dialog DA1458x; truncated-L2CAP crash. Verify SDK <= 5.0.4."},
    {"DA146",
     "SweynTooth CVE-2019-17518 (Dialog DA14680)",
     "Dialog DA1468x; silent length overflow. Verify SDK version."},
    {"PSoC",
     "SweynTooth CVE-2019-16336/17061 (Cypress PSoC)",
     "Cypress PSoC4/6 BLE component; verify component version."},
    {"CYBL",
     "SweynTooth CVE-2019-16336/17061 (Cypress PSoC)",
     "Cypress PSoC BLE module; verify component version."},
    {"WB55",
     "SweynTooth CVE-2019-19192 (ST STM32WB55)",
     "ST WB55; sequential-ATT deadlock. Verify SDK <= V1.3.0."},
    {"STM32WB",
     "SweynTooth CVE-2019-19192 (ST STM32WB)",
     "ST STM32WB BLE stack; verify SDK <= V1.3.0."},
};

size_t bce_cve_match(
    const char* manufacturer,
    const char* model,
    const char* firmware,
    bool has_dfu_service,
    bool dfu_writable,
    BceCveMatch* out,
    size_t max) {
    (void)firmware; /* reserved: version gating is a manual verify step */
    size_t n = 0;
    if(!out || max == 0) return 0;

    /* structural firmware-overwrite / RCE class */
    if(has_dfu_service && dfu_writable && n < max) {
        out[n].id = "RCE-class: writable OTA/DFU";
        out[n].sev = BceVulnHigh;
        out[n].desc = "Exposed writable firmware-update control point can flash "
                      "arbitrary firmware (code execution). Verify it enforces signing.";
        n++;
    }

    for(size_t i = 0; i < sizeof(kSigs) / sizeof(kSigs[0]) && n < max; i++) {
        if(id_has(manufacturer, model, kSigs[i].needle)) {
            /* de-dupe identical advisory ids (e.g. TLSR + Telink) */
            bool dup = false;
            for(size_t j = 0; j < n; j++)
                if(out[j].id == kSigs[i].id) dup = true;
            if(dup) continue;
            out[n].id = kSigs[i].id;
            out[n].sev = BceVulnHigh;
            out[n].desc = kSigs[i].desc;
            n++;
        }
    }
    return n;
}
