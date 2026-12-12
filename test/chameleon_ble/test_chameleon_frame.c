#include "chameleon_frame.h"
#include <stdio.h>
#include <string.h>

static int failures = 0;
#define CHECK(cond, msg)                      \
    do {                                      \
        if(!(cond)) {                         \
            printf("FAIL: %s\n", msg);        \
            failures++;                       \
        } else {                              \
            printf("ok:   %s\n", msg);        \
        }                                     \
    } while(0)

int main(void) {
    // test_lrc_known
    {
        uint8_t a[] = {0x11};
        CHECK(chameleon_lrc(a, 1) == 0xEF, "lrc {0x11} == 0xEF");
    }
    {
        uint8_t h[] = {0x11, 0xEF, 0x03, 0xE8, 0x00, 0x00, 0x00, 0x00};
        CHECK(chameleon_lrc(h, 8) == 0x15, "lrc 8-byte GET_APP_VERSION header == 0x15");
    }

    // test_encode_get_app_version (cmd 1000, no data)
    {
        uint8_t out[32];
        size_t n = chameleon_frame_encode(1000, NULL, 0, out, sizeof out);
        uint8_t exp[] = {0x11, 0xEF, 0x03, 0xE8, 0x00, 0x00, 0x00, 0x00, 0x15, 0x00};
        CHECK(
            n == sizeof exp && memcmp(out, exp, n) == 0,
            "encode GET_APP_VERSION == 11 EF 03 E8 00 00 00 00 15 00");
    }

    // test_decode_version_resp
    {
        uint8_t resp[] = {0x11, 0xEF, 0x03, 0xE8, 0x00, 0x68, 0x00, 0x02, 0xAB, 0x02, 0x03, 0xFB};
        uint16_t cmd = 0, status = 0, len = 0;
        const uint8_t* data = NULL;
        bool ok = chameleon_frame_decode(resp, sizeof resp, &cmd, &status, &data, &len);
        CHECK(
            ok && cmd == 1000 && status == 0x0068 && len == 2 && data && data[0] == 0x02 &&
                data[1] == 0x03,
            "decode version resp -> cmd 1000, status 0x68, len 2, data {02,03}");
    }

    // test_decode_rejects_bad_lrc (last byte corrupted)
    {
        uint8_t bad[] = {0x11, 0xEF, 0x03, 0xE8, 0x00, 0x68, 0x00, 0x02, 0xAB, 0x02, 0x03, 0xFF};
        uint16_t cmd, status, len;
        const uint8_t* data;
        CHECK(
            !chameleon_frame_decode(bad, sizeof bad, &cmd, &status, &data, &len),
            "decode rejects bad data-lrc");
    }

    printf(failures ? "\n%d FAILURE(S)\n" : "\nALL PASS\n", failures);
    return failures ? 1 : 0;
}
