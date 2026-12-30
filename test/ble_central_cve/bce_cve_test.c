#include "bce_cve.h"
#include <stdio.h>
#include <string.h>

static int failures = 0;
#define CHECK(cond, msg)               \
    do {                               \
        if(!(cond)) {                  \
            printf("FAIL: %s\n", msg); \
            failures++;                \
        }                              \
    } while(0)

static bool has_id(const BceCveMatch* m, size_t n, const char* needle) {
    for(size_t i = 0; i < n; i++)
        if(m[i].id && strstr(m[i].id, needle)) return true;
    return false;
}

static void test_dfu_structural(void) {
    BceCveMatch out[8];
    size_t n = bce_cve_match("ACME", "Widget", "1.0", true, true, out, 8);
    CHECK(n >= 1, "dfu: writable DFU produces a match");
    CHECK(has_id(out, n, "RCE"), "dfu: match flagged as RCE-class");
    /* DFU present but NOT writable -> no structural RCE match */
    size_t n2 = bce_cve_match("ACME", "Widget", "1.0", true, false, out, 8);
    CHECK(!has_id(out, n2, "RCE"), "dfu: non-writable DFU is not RCE-class");
}

static void test_sweyntooth_telink(void) {
    BceCveMatch out[8];
    size_t n = bce_cve_match("Telink Semiconductor", "TLSR8258", "0.9", false, false, out, 8);
    CHECK(n >= 1, "telink: produces a match");
    CHECK(has_id(out, n, "CVE-2019-19194"), "telink: cites Zero-LTK CVE");
}

static void test_sweyntooth_ti_model(void) {
    BceCveMatch out[8];
    size_t n = bce_cve_match("Texas Instruments", "CC2640R2", NULL, false, false, out, 8);
    CHECK(n >= 1, "ti: CC2640 matches SweynTooth");
    CHECK(has_id(out, n, "SweynTooth"), "ti: labelled SweynTooth");
}

static void test_case_insensitive(void) {
    BceCveMatch out[8];
    size_t n = bce_cve_match(NULL, "da14580 ble", NULL, false, false, out, 8);
    CHECK(has_id(out, n, "SweynTooth"), "dialog: lowercase da14580 still matches");
}

static void test_benign(void) {
    BceCveMatch out[8];
    size_t n = bce_cve_match("Garmin", "Fenix", "5.2", false, false, out, 8);
    CHECK(n == 0, "benign: no false positives");
}

static void test_null_safe(void) {
    BceCveMatch out[8];
    size_t n = bce_cve_match(NULL, NULL, NULL, false, false, out, 8);
    CHECK(n == 0, "null: all-NULL is safe and empty");
}

int main(void) {
    test_dfu_structural();
    test_sweyntooth_telink();
    test_sweyntooth_ti_model();
    test_case_insensitive();
    test_benign();
    test_null_safe();
    if(failures == 0) {
        printf("ALL PASS\n");
        return 0;
    }
    printf("%d FAILURE(S)\n", failures);
    return 1;
}
