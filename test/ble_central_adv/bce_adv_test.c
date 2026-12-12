#include "bce_adv.h"
#include "central.h"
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

static void test_find_present_and_absent(void) {
    /* [len][type][val]: flags(0x01)=0x06 ; name(0x09)="Hi" */
    uint8_t buf[] = {0x02, 0x01, 0x06, 0x03, 0x09, 'H', 'i'};
    const uint8_t* val = NULL;
    uint8_t vlen = 0;
    CHECK(bce_adv_find(buf, sizeof(buf), 0x09, &val, &vlen), "finds name record");
    CHECK(vlen == 2 && val && val[0] == 'H' && val[1] == 'i', "name value correct");
    CHECK(!bce_adv_find(buf, sizeof(buf), 0x0A, &val, &vlen), "absent type returns false");
}

static void test_malformed_length_no_overread(void) {
    /* second record claims length 0x7F but only a couple of bytes remain */
    uint8_t buf[] = {0x02, 0x01, 0x06, 0x7F, 0x09, 'X'};
    const uint8_t* val = NULL;
    uint8_t vlen = 0;
    CHECK(bce_adv_find(buf, sizeof(buf), 0x01, &val, &vlen), "valid first record still found");
    CHECK(!bce_adv_find(buf, sizeof(buf), 0x09, &val, &vlen), "overlong record not accepted");
}

static void test_get_name(void) {
    uint8_t buf[] = {0x05, 0x09, 'T', 'a', 'g', '!'};
    BleCentralAdvReport r = make_report(buf, sizeof(buf));
    char name[16] = {0};
    CHECK(bce_adv_get_name(&r, name, sizeof(name)), "get_name succeeds");
    CHECK(strcmp(name, "Tag!") == 0, "name string correct");
}

static void test_has_service16(void) {
    /* complete 16-bit UUID list (0x03): 0x180A, 0x180F little-endian */
    uint8_t buf[] = {0x05, 0x03, 0x0A, 0x18, 0x0F, 0x18};
    BleCentralAdvReport r = make_report(buf, sizeof(buf));
    CHECK(bce_adv_has_service16(&r, 0x180A), "has 0x180A");
    CHECK(bce_adv_has_service16(&r, 0x180F), "has 0x180F");
    CHECK(!bce_adv_has_service16(&r, 0x1812), "lacks 0x1812");
}

int main(void) {
    test_find_present_and_absent();
    test_malformed_length_no_overread();
    test_get_name();
    test_has_service16();
    if(failures == 0) {
        printf("ALL PASS\n");
        return 0;
    }
    printf("%d FAILURE(S)\n", failures);
    return 1;
}
