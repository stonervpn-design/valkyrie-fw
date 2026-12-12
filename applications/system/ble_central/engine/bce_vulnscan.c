#include "bce_vulnscan.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BCE_VULN_MAX 64

#define UUID_DFU 0xFE59 /* Nordic Secure DFU / OTA */
#define UUID_DIS 0x180A /* Device Information Service */

/* DIS characteristic UUIDs */
#define DIS_MANUFACTURER 0x2A29
#define DIS_MODEL        0x2A24
#define DIS_SERIAL       0x2A25
#define DIS_FW_REV       0x2A26
#define DIS_HW_REV       0x2A27
#define DIS_SW_REV       0x2A28

#define PROP_READ         0x02
#define PROP_WRITE_NO_RSP 0x04
#define PROP_WRITE        0x08
#define PROP_NOTIFY       0x10
#define PROP_INDICATE     0x20
#define PROP_WRITABLE     (PROP_WRITE_NO_RSP | PROP_WRITE)
#define PROP_STREAMING    (PROP_NOTIFY | PROP_INDICATE)

static uint16_t uuid16(const uint8_t* uuid, uint8_t len) {
    return (len == 2) ? (uint16_t)(uuid[0] | (uuid[1] << 8)) : 0;
}

typedef struct {
    BceVulnFinding items[BCE_VULN_MAX];
    size_t count;
} Acc;

static void add(
    Acc* a, BceVulnSeverity sev, uint16_t handle, const char* text, const char* detail) {
    if(a->count >= BCE_VULN_MAX) return;
    BceVulnFinding* f = &a->items[a->count++];
    f->detail = detail;
    f->sev = sev;
    f->handle = handle;
    snprintf(f->text, sizeof(f->text), "%s", text);
}

static const char* dis_field_name(uint16_t u) {
    switch(u) {
    case DIS_MANUFACTURER: return "manufacturer";
    case DIS_MODEL: return "model";
    case DIS_SERIAL: return "serial";
    case DIS_FW_REV: return "fw rev";
    case DIS_HW_REV: return "hw rev";
    case DIS_SW_REV: return "sw rev";
    default: return NULL;
    }
}

static void analyze_char(Acc* a, BceCharacteristic* c, bool parent_dangerous, bool parent_is_dis) {
    uint16_t h = bce_char_value_handle(c);
    uint8_t props = bce_char_props(c);
    uint8_t clen = 0;
    const uint8_t* cu = bce_char_uuid(c, &clen);
    uint16_t cu16 = uuid16(cu, clen);
    char text[64];

    if(props & PROP_WRITABLE) {
        if(parent_dangerous) {
            snprintf(text, sizeof(text), "Writable control pt %04X (no auth)", h);
            add(a,
                BceVulnHigh,
                h,
                text,
                "Command/firmware interface writable over an unpaired link - "
                "an attacker could drive the device or push firmware.");
        } else {
            snprintf(text, sizeof(text), "Auth-free writable char %04X", h);
            add(a,
                BceVulnMed,
                h,
                text,
                "Writable with no bonding/encryption required; verify with the "
                "active probe before trusting it.");
        }
    }

    if(parent_is_dis && (props & PROP_READ)) {
        const char* field = dis_field_name(cu16);
        if(field) {
            uint8_t vlen = 0;
            const uint8_t* v = bce_char_value(c, &vlen);
            char val[40];
            size_t j = 0;
            for(uint8_t i = 0; i < vlen && j < sizeof(val) - 1; i++) {
                char ch = (char)v[i];
                val[j++] = (ch >= 0x20 && ch < 0x7F) ? ch : '.';
            }
            val[j] = '\0';
            BceVulnSeverity sev = (cu16 == DIS_SERIAL) ? BceVulnLow : BceVulnInfo;
            snprintf(text, sizeof(text), "Discloses %s: %s", field, val);
            add(a,
                sev,
                h,
                text,
                (cu16 == DIS_SERIAL) ?
                    "Unique serial readable without pairing - a strong tracking identifier." :
                    "Readable without pairing; helps fingerprint the exact device/model.");
        }
    }

    if(props & PROP_STREAMING) {
        snprintf(text, sizeof(text), "Unencrypted notifications %04X", h);
        add(a,
            BceVulnLow,
            h,
            text,
            "Pushes data to any client over an unencrypted link; may leak sensor/state data.");
    }
}

static void sort_desc(BceVulnFinding* f, size_t n) {
    /* insertion sort, stable within equal severity (preserves discovery order) */
    for(size_t i = 1; i < n; i++) {
        BceVulnFinding key = f[i];
        size_t j = i;
        while(j > 0 && f[j - 1].sev < key.sev) {
            f[j] = f[j - 1];
            j--;
        }
        f[j] = key;
    }
}

size_t bce_vulnscan_run(const BceDevice* dev, BceLinkFacts lf, BceVulnFinding* out, size_t max) {
    /* Acc holds a 64-entry finding array (~4.6 KB) — far too big for the app's
     * 4 KB stack, so it lives on the heap. (Host tests passed only because the
     * host stack is large; on-device this overflowed and MPU-faulted.) */
    Acc* a = malloc(sizeof(Acc));
    if(!a) return 0;
    a->count = 0;

    if(lf.addr_type == 0)
        add(a,
            BceVulnLow,
            0,
            "Public address (trackable)",
            "A fixed public MAC lets anyone correlate and track this device over time.");
    if(lf.has_name)
        add(a,
            BceVulnInfo,
            0,
            "Advertises a device name",
            "Broadcasts an identifying name to anyone scanning nearby.");
    if(lf.has_appearance)
        add(a,
            BceVulnInfo,
            0,
            "Advertises an appearance value",
            "Broadcasts a device category/appearance to passive scanners.");

    for(size_t si = 0; si < bce_device_service_count(dev); si++) {
        BceService* s = bce_device_service_at(dev, si);
        uint8_t slen = 0;
        const uint8_t* su = bce_service_uuid(s, &slen);
        uint16_t su16 = uuid16(su, slen);
        bool is_dfu = (su16 == UUID_DFU);
        bool is_vendor = (slen == 16);
        bool is_dis = (su16 == UUID_DIS);
        bool dangerous = is_dfu || is_vendor;

        if(is_dfu) {
            char t[64];
            snprintf(t, sizeof(t), "OTA/DFU service reachable @ %04X", bce_service_start(s));
            add(a,
                BceVulnHigh,
                bce_service_start(s),
                t,
                "Over-the-air firmware update service exposed; a writable control "
                "point here can flash attacker firmware.");
        }

        for(size_t ci = 0; ci < bce_service_char_count(s); ci++) {
            analyze_char(a, bce_service_char_at(s, ci), dangerous, is_dis);
        }
    }

    sort_desc(a->items, a->count);

    size_t n = (a->count < max) ? a->count : max;
    for(size_t i = 0; i < n; i++) out[i] = a->items[i];
    free(a);
    return n;
}
