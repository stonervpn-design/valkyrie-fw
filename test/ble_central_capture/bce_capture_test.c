#include "bce_capture.h"
#include "bce_model.h"
#include <stdio.h>
#include <string.h>

static int failures = 0;
#define CHECK(cond, msg)                                           \
    do {                                                           \
        if(!(cond)) {                                              \
            printf("FAIL: %s (%s:%d)\n", msg, __FILE__, __LINE__); \
            failures++;                                            \
        }                                                          \
    } while(0)

static BceDevice* build_device(void) {
    uint8_t addr[6] = {0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF};
    BceDevice* d = bce_device_alloc(addr, 0);
    uint8_t u180a[2] = {0x0A, 0x18};
    BceService* s = bce_device_add_service(d, 0x0001, 0x0007, u180a, 2);
    uint8_t cu[2] = {0x19, 0x2A};
    bce_service_add_char(s, 0x0003, 0x02, cu, 2); /* read-only, no value */
    BceCharacteristic* c2 = bce_service_add_char(s, 0x0005, 0x02 | 0x10, cu, 2);
    uint8_t val[3] = {0xDE, 0xAD, 0xBE};
    bce_char_set_value(c2, val, 3);
    return d;
}

static void test_format_contains_device_and_chars(void) {
    BceDevice* d = build_device();
    char out[1024];
    size_t n = bce_capture_format(d, "Standard GATT service", out, sizeof(out));
    CHECK(n > 0 && n < sizeof(out), "returns a reasonable length");
    CHECK(strstr(out, "AA:BB:CC:DD:EE:FF") != NULL, "contains address");
    CHECK(strstr(out, "Standard GATT service") != NULL, "contains profile name");
    CHECK(strstr(out, "0003") != NULL, "contains first char handle");
    CHECK(strstr(out, "0005") != NULL, "contains second char handle");
    CHECK(strstr(out, "DEADBE") != NULL, "contains cached value hex");
    bce_device_free(d);
}

static void test_format_truncates(void) {
    BceDevice* d = build_device();
    char out[16];
    size_t n = bce_capture_format(d, "x", out, sizeof(out));
    CHECK(n < sizeof(out), "truncated length under buffer size");
    CHECK(out[sizeof(out) - 1] == '\0' || strlen(out) < sizeof(out), "NUL-terminated, no overflow");
    bce_device_free(d);
}

int main(void) {
    test_format_contains_device_and_chars();
    test_format_truncates();
    if(failures == 0) {
        printf("ALL PASS\n");
        return 0;
    }
    printf("%d FAILURE(S)\n", failures);
    return 1;
}
