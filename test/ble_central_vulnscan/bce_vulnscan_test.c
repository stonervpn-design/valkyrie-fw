#include "bce_vulnscan.h"
#include "bce_model.h"
#include <stdio.h>
#include <string.h>

static int failures = 0;
#define CHECK(cond, msg)                                 \
    do {                                                 \
        if(!(cond)) {                                    \
            printf("FAIL: %s\n", msg);                   \
            failures++;                                  \
        }                                                \
    } while(0)

static const uint8_t ADDR[6] = {1, 2, 3, 4, 5, 6};

/* little-endian 16-bit UUID bytes */
static void u16(uint8_t out[2], uint16_t v) {
    out[0] = v & 0xFF;
    out[1] = v >> 8;
}

static bool any_contains(const BceVulnFinding* f, size_t n, const char* needle) {
    for(size_t i = 0; i < n; i++)
        if(strstr(f[i].text, needle)) return true;
    return false;
}

static void test_dfu_service_high(void) {
    uint8_t uu[2];
    u16(uu, 0xFE59);
    BceDevice* d = bce_device_alloc(ADDR, 1);
    bce_device_add_service(d, 0x0010, 0x0020, uu, 2);
    BceVulnFinding out[16];
    BceLinkFacts lf = {.addr_type = 1};
    size_t n = bce_vulnscan_run(d, lf, out, 16);
    CHECK(n >= 1, "DFU: at least one finding");
    CHECK(out[0].sev == BceVulnHigh, "DFU: top finding is High");
    CHECK(
        any_contains(out, n, "DFU") || any_contains(out, n, "OTA"),
        "DFU: finding mentions DFU/OTA");
    bce_device_free(d);
}

static void test_vendor_writable_high(void) {
    uint8_t svc[16] = {0x9E, 0xCA, 0xDC, 0x24, 0x0E, 0xE5, 0xA9, 0xE0,
                       0x93, 0xF3, 0xA3, 0xB5, 0x01, 0x00, 0x40, 0x6E};
    uint8_t chr[16];
    memcpy(chr, svc, 16);
    chr[12] = 0x02; /* RX */
    BceDevice* d = bce_device_alloc(ADDR, 1);
    BceService* s = bce_device_add_service(d, 0x0030, 0x0040, svc, 16);
    bce_service_add_char(s, 0x0032, 0x08, chr, 16); /* write-with-response */
    BceVulnFinding out[16];
    BceLinkFacts lf = {.addr_type = 1};
    size_t n = bce_vulnscan_run(d, lf, out, 16);
    CHECK(n >= 1, "vendor writable: a finding");
    CHECK(out[0].sev == BceVulnHigh, "vendor writable 128-bit: High");
    CHECK(any_contains(out, n, "0032"), "vendor writable: names the handle");
    bce_device_free(d);
}

static void test_dis_disclosure_value(void) {
    uint8_t svc[2], chr[2];
    u16(svc, 0x180A);
    u16(chr, 0x2A29); /* manufacturer */
    BceDevice* d = bce_device_alloc(ADDR, 1);
    BceService* s = bce_device_add_service(d, 0x0001, 0x0009, svc, 2);
    BceCharacteristic* c = bce_service_add_char(s, 0x0003, 0x02, chr, 2); /* read */
    bce_char_set_value(c, (const uint8_t*)"ACME", 4);
    BceVulnFinding out[16];
    BceLinkFacts lf = {.addr_type = 1};
    size_t n = bce_vulnscan_run(d, lf, out, 16);
    CHECK(any_contains(out, n, "ACME"), "DIS: discloses the read value");
    bce_device_free(d);
}

static void test_empty_tree(void) {
    BceDevice* d = bce_device_alloc(ADDR, 1);
    BceVulnFinding out[16];
    BceLinkFacts lf = {.addr_type = 1};
    size_t n = bce_vulnscan_run(d, lf, out, 16);
    CHECK(n == 0, "empty tree: zero findings");
    bce_device_free(d);
}

static void test_max_cap_and_order(void) {
    /* produce multiple findings incl. a High (DFU) and Info (public addr + name) */
    uint8_t uu[2];
    u16(uu, 0xFE59);
    BceDevice* d = bce_device_alloc(ADDR, 0); /* public -> trackable Low */
    bce_device_add_service(d, 0x0010, 0x0020, uu, 2);
    BceVulnFinding out[1];
    BceLinkFacts lf = {.addr_type = 0, .has_name = true};
    size_t n = bce_vulnscan_run(d, lf, out, 1);
    CHECK(n <= 1, "max=1: never writes past max");
    CHECK(n == 1 && out[0].sev == BceVulnHigh, "max=1: keeps the highest-severity finding");
    bce_device_free(d);
}

static void test_long_value_truncates(void) {
    uint8_t svc[2], chr[2];
    u16(svc, 0x180A);
    u16(chr, 0x2A29);
    uint8_t big[80];
    memset(big, 'A', sizeof(big));
    BceDevice* d = bce_device_alloc(ADDR, 1);
    BceService* s = bce_device_add_service(d, 0x0001, 0x0009, svc, 2);
    BceCharacteristic* c = bce_service_add_char(s, 0x0003, 0x02, chr, 2);
    bce_char_set_value(c, big, 80);
    BceVulnFinding out[16];
    BceLinkFacts lf = {.addr_type = 1};
    size_t n = bce_vulnscan_run(d, lf, out, 16);
    for(size_t i = 0; i < n; i++) CHECK(strlen(out[i].text) <= 63, "text within 63 chars");
    bce_device_free(d);
}

static void test_findings_have_detail(void) {
    uint8_t uu[2];
    u16(uu, 0xFE59);
    BceDevice* d = bce_device_alloc(ADDR, 0);
    bce_device_add_service(d, 0x0010, 0x0020, uu, 2);
    BceVulnFinding out[16];
    BceLinkFacts lf = {.addr_type = 0, .has_name = true};
    size_t n = bce_vulnscan_run(d, lf, out, 16);
    CHECK(n >= 2, "detail: multiple findings produced");
    for(size_t i = 0; i < n; i++) {
        CHECK(out[i].detail != NULL, "detail: every finding has a non-NULL detail");
        CHECK(out[i].detail && strlen(out[i].detail) > 0, "detail: non-empty");
    }
    /* the DFU finding (High, sorted first) explains the OTA/firmware risk */
    CHECK(out[0].detail && strstr(out[0].detail, "firmware") != NULL, "detail: DFU names firmware risk");
    bce_device_free(d);
}

int main(void) {
    test_dfu_service_high();
    test_findings_have_detail();
    test_vendor_writable_high();
    test_dis_disclosure_value();
    test_empty_tree();
    test_max_cap_and_order();
    test_long_value_truncates();
    if(failures == 0) {
        printf("ALL PASS\n");
        return 0;
    }
    printf("%d FAILURE(S)\n", failures);
    return 1;
}
