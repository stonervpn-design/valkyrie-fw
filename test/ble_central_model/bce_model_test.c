#include "bce_model.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

static int failures = 0;
#define CHECK(cond, msg)                                 \
    do {                                                 \
        if(!(cond)) {                                    \
            printf("FAIL: %s (%s:%d)\n", msg, __FILE__, __LINE__); \
            failures++;                                  \
        }                                                \
    } while(0)

static void test_add_service_and_char_roundtrip(void) {
    uint8_t addr[6] = {1, 2, 3, 4, 5, 6};
    BceDevice* d = bce_device_alloc(addr, 0);
    CHECK(d != NULL, "alloc returns device");

    uint8_t u180a[2] = {0x0A, 0x18};
    uint8_t u180f[2] = {0x0F, 0x18};
    BceService* s1 = bce_device_add_service(d, 0x0001, 0x0007, u180a, 2);
    BceService* s2 = bce_device_add_service(d, 0x0008, 0x000F, u180f, 2);
    CHECK(s1 != NULL && s2 != NULL, "two services added");
    CHECK(bce_device_service_count(d) == 2, "service count is 2");
    CHECK(bce_device_service_at(d, 0) == s1, "service_at 0 is s1");
    CHECK(bce_device_service_at(d, 1) == s2, "service_at 1 is s2");

    uint8_t cu[2] = {0x19, 0x2A};
    BceCharacteristic* c1 = bce_service_add_char(s1, 0x0003, 0x02 | 0x10, cu, 2);
    BceCharacteristic* c2 = bce_service_add_char(s1, 0x0005, 0x08, cu, 2);
    CHECK(c1 != NULL && c2 != NULL, "two chars added");
    CHECK(bce_service_char_count(s1) == 2, "char count is 2");
    CHECK(bce_service_char_at(s1, 0) == c1, "char_at 0 is c1");
    CHECK(bce_char_value_handle(c1) == 0x0003, "c1 value handle");
    CHECK(bce_char_props(c1) == (0x02 | 0x10), "c1 props");

    bce_char_set_cccd(c1, 0x0004);
    CHECK(bce_char_cccd_handle(c1) == 0x0004, "c1 cccd handle set");

    bce_device_free(d);
}

static void test_set_value_truncates(void) {
    uint8_t addr[6] = {0};
    BceDevice* d = bce_device_alloc(addr, 0);
    uint8_t u[2] = {0, 0};
    BceService* s = bce_device_add_service(d, 1, 9, u, 2);
    BceCharacteristic* c = bce_service_add_char(s, 2, 0x02, u, 2);

    uint8_t big[255];
    for(int i = 0; i < 255; i++) big[i] = (uint8_t)i;
    bce_char_set_value(c, big, 255);

    uint8_t out_len = 0;
    const uint8_t* v = bce_char_value(c, &out_len);
    CHECK(out_len == BCE_CHAR_VALUE_MAX, "value truncated to BCE_CHAR_VALUE_MAX");
    CHECK(v[0] == 0 && v[1] == 1, "first bytes preserved");
    CHECK(v[BCE_CHAR_VALUE_MAX - 1] == (uint8_t)(BCE_CHAR_VALUE_MAX - 1), "last kept byte correct");

    bce_device_free(d);
}

static void test_free_releases_all(void) {
    uint8_t addr[6] = {9, 9, 9, 9, 9, 9};
    BceDevice* d = bce_device_alloc(addr, 1);
    uint8_t u[2] = {0, 0};
    for(int si = 0; si < 5; si++) {
        BceService* s = bce_device_add_service(d, si * 10 + 1, si * 10 + 9, u, 2);
        for(int ci = 0; ci < 4; ci++) {
            BceCharacteristic* c = bce_service_add_char(s, si * 10 + 2 + ci, 0x02, u, 2);
            uint8_t val[8] = {1, 2, 3, 4, 5, 6, 7, 8};
            bce_char_set_value(c, val, 8);
        }
    }
    bce_device_free(d); /* must not crash / double free */
    CHECK(1, "free completed");
}

int main(void) {
    test_add_service_and_char_roundtrip();
    test_set_value_truncates();
    test_free_releases_all();
    if(failures == 0) {
        printf("ALL PASS\n");
        return 0;
    }
    printf("%d FAILURE(S)\n", failures);
    return 1;
}
