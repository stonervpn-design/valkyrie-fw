#include "bce_gattdict.h"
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

static void u16(uint8_t o[2], uint16_t v) {
    o[0] = v & 0xFF;
    o[1] = v >> 8;
}

static void test_service_names(void) {
    uint8_t u[2];
    u16(u, 0x180A);
    CHECK(
        bce_gatt_service_name(u, 2) && strcmp(bce_gatt_service_name(u, 2), "Device Information") == 0,
        "0x180A = Device Information");
    CHECK(bce_gatt_service_meaning(u, 2) != NULL, "0x180A has meaning");
    u16(u, 0x180F);
    CHECK(
        bce_gatt_service_name(u, 2) && strcmp(bce_gatt_service_name(u, 2), "Battery") == 0,
        "0x180F = Battery");
}

static void test_char_names(void) {
    uint8_t u[2];
    u16(u, 0x2A19);
    CHECK(
        bce_gatt_char_name(u, 2) && strcmp(bce_gatt_char_name(u, 2), "Battery Level") == 0,
        "0x2A19 = Battery Level");
    u16(u, 0x2A00);
    CHECK(
        bce_gatt_char_name(u, 2) && strcmp(bce_gatt_char_name(u, 2), "Device Name") == 0,
        "0x2A00 = Device Name");
}

static void test_unknown_vendor(void) {
    uint8_t v128[16] = {0};
    v128[15] = 0xAB;
    CHECK(bce_gatt_service_name(v128, 16) == NULL, "128-bit vendor service = NULL");
    CHECK(bce_gatt_char_name(v128, 16) == NULL, "128-bit vendor char = NULL");
}

static void test_decode_battery(void) {
    uint8_t u[2];
    u16(u, 0x2A19);
    uint8_t v = 91;
    char out[32];
    CHECK(bce_gatt_decode_value(u, 2, &v, 1, out, sizeof(out)), "battery decodes");
    CHECK(strstr(out, "91") != NULL, "battery shows 91");
}

static void test_decode_appearance(void) {
    uint8_t u[2];
    u16(u, 0x2A01);
    uint8_t v[2];
    u16(v, 0x0040); /* category 1 = Phone */
    char out[32];
    CHECK(bce_gatt_decode_value(u, 2, v, 2, out, sizeof(out)), "appearance decodes");
    CHECK(strstr(out, "Phone") != NULL, "appearance 0x0040 = Phone");
}

static void test_decode_string(void) {
    uint8_t u[2];
    u16(u, 0x2A29); /* manufacturer */
    char out[32];
    CHECK(
        bce_gatt_decode_value(u, 2, (const uint8_t*)"ACME", 4, out, sizeof(out)),
        "manufacturer string decodes");
    CHECK(strstr(out, "ACME") != NULL, "shows ACME");
}

static void test_decode_unknown_false(void) {
    uint8_t u[2];
    u16(u, 0x2AFF); /* not in decoders */
    uint8_t v = 1;
    char out[32];
    CHECK(!bce_gatt_decode_value(u, 2, &v, 1, out, sizeof(out)), "unknown char = not decoded");
}

int main(void) {
    test_service_names();
    test_char_names();
    test_unknown_vendor();
    test_decode_battery();
    test_decode_appearance();
    test_decode_string();
    test_decode_unknown_false();
    if(failures == 0) {
        printf("ALL PASS\n");
        return 0;
    }
    printf("%d FAILURE(S)\n", failures);
    return 1;
}
