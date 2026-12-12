#include "bce_capture.h"
#include <stdio.h>
#include <stdarg.h>
#include <string.h>

static void app(char* out, size_t cap, size_t* pos, const char* fmt, ...) {
    if(*pos >= cap) return;
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(out + *pos, cap - *pos, fmt, ap);
    va_end(ap);
    if(n < 0) return;
    *pos += (size_t)n;
    if(*pos >= cap) *pos = cap - 1; /* vsnprintf truncated + NUL-terminated */
}

static void append_uuid(char* out, size_t cap, size_t* pos, const uint8_t* uuid, uint8_t len) {
    if(len == 2) {
        app(out, cap, pos, "0x%02X%02X", uuid[1], uuid[0]);
    } else {
        for(uint8_t i = 0; i < len; i++) app(out, cap, pos, "%02X", uuid[i]);
    }
}

static void append_props(char* out, size_t cap, size_t* pos, uint8_t p) {
    app(out, cap, pos, "%s%s%s%s%s",
        (p & 0x02) ? "R" : "",
        (p & 0x04) ? "w" : "", /* write without response */
        (p & 0x08) ? "W" : "",
        (p & 0x10) ? "N" : "",
        (p & 0x20) ? "I" : "");
}

size_t bce_capture_format(const BceDevice* d, const char* profile_name, char* out, size_t out_size) {
    if(!out || out_size == 0) return 0;
    out[0] = '\0';
    size_t pos = 0;
    const uint8_t* a = bce_device_addr(d);
    app(out, out_size, &pos, "BLE Central capture\n");
    app(out, out_size, &pos, "Address: %02X:%02X:%02X:%02X:%02X:%02X (type %u)\n",
        a[0], a[1], a[2], a[3], a[4], a[5], bce_device_addr_type(d));
    app(out, out_size, &pos, "Profile: %s\n", profile_name ? profile_name : "(none)");
    app(out, out_size, &pos, "Services: %u\n\n", (unsigned)bce_device_service_count(d));

    for(size_t si = 0; si < bce_device_service_count(d); si++) {
        BceService* s = bce_device_service_at(d, si);
        uint8_t ulen = 0;
        const uint8_t* uuid = bce_service_uuid(s, &ulen);
        app(out, out_size, &pos, "Service ");
        append_uuid(out, out_size, &pos, uuid, ulen);
        app(out, out_size, &pos, " [%04X-%04X]\n", bce_service_start(s), bce_service_end(s));

        for(size_t ci = 0; ci < bce_service_char_count(s); ci++) {
            BceCharacteristic* c = bce_service_char_at(s, ci);
            uint8_t culen = 0;
            const uint8_t* cuuid = bce_char_uuid(c, &culen);
            app(out, out_size, &pos, "  char %04X ", bce_char_value_handle(c));
            append_props(out, out_size, &pos, bce_char_props(c));
            app(out, out_size, &pos, " ");
            append_uuid(out, out_size, &pos, cuuid, culen);
            uint8_t vlen = 0;
            const uint8_t* v = bce_char_value(c, &vlen);
            if(vlen > 0) {
                app(out, out_size, &pos, " = ");
                for(uint8_t i = 0; i < vlen; i++) app(out, out_size, &pos, "%02X", v[i]);
            }
            app(out, out_size, &pos, "\n");
        }
        app(out, out_size, &pos, "\n");
    }
    return strlen(out);
}
