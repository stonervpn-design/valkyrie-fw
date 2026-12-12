#include "bce_profiles.h"
#include <furi_ble/central.h>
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

static BleCentralAdvReport make_report(const uint8_t* data, uint8_t len) {
    BleCentralAdvReport r;
    memset(&r, 0, sizeof(r));
    r.data_len = len;
    memcpy(r.data, data, len);
    return r;
}

/* Nordic UART Service 6E400001-B5A3-F393-E0A9-E50E24DCCA9E, little-endian. */
static const uint8_t NUS_LE[16] = {
    0x9E, 0xCA, 0xDC, 0x24, 0x0E, 0xE5, 0xA9, 0xE0,
    0x93, 0xF3, 0xA3, 0xB5, 0x01, 0x00, 0x40, 0x6E};

static void test_nordic_uart_match(void) {
    uint8_t buf[18];
    buf[0] = 0x11; /* len = 17 */
    buf[1] = 0x07; /* complete 128-bit service UUID list */
    memcpy(&buf[2], NUS_LE, 16);
    BleCentralAdvReport r = make_report(buf, sizeof(buf));
    const BceProfile* p = bce_profile_identify(&r);
    CHECK(p != NULL, "identify non-null for NUS");
    CHECK(p->klass == BceClassNordicUart, "NUS classified as NordicUart");
    CHECK(strstr(p->name, "Nordic UART") != NULL, "name mentions Nordic UART");
}

static void test_findmy_tracker_match(void) {
    /* Apple manufacturer data: company 0x004C, type 0x12 (Find My) */
    uint8_t buf[] = {0x05, 0xFF, 0x4C, 0x00, 0x12, 0x00};
    BleCentralAdvReport r = make_report(buf, sizeof(buf));
    const BceProfile* p = bce_profile_identify(&r);
    CHECK(p != NULL && p->klass == BceClassFindMyTracker, "Apple FindMy tracker classified");
}

static void test_generic_fallback(void) {
    BleCentralAdvReport r = make_report((const uint8_t*)"", 0);
    const BceProfile* p = bce_profile_identify(&r);
    CHECK(p != NULL, "generic fallback is non-null");
    CHECK(p->klass == BceClassGeneric, "empty report is Generic");
}

static void test_precedence_specific_wins(void) {
    /* NUS is a 128-bit service, so it also matches the generic command-endpoint
     * heuristic (any 128-bit service). The specific NUS entry must win. */
    uint8_t buf[18];
    buf[0] = 0x11;
    buf[1] = 0x07;
    memcpy(&buf[2], NUS_LE, 16);
    BleCentralAdvReport r = make_report(buf, sizeof(buf));
    const BceProfile* p = bce_profile_identify(&r);
    CHECK(p->klass == BceClassNordicUart, "specific NUS beats generic command-endpoint");
}

int main(void) {
    test_nordic_uart_match();
    test_findmy_tracker_match();
    test_generic_fallback();
    test_precedence_specific_wins();
    if(failures == 0) {
        printf("ALL PASS\n");
        return 0;
    }
    printf("%d FAILURE(S)\n", failures);
    return 1;
}
