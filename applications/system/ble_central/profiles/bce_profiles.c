#include "bce_profiles.h"
#include "../engine/bce_adv.h"
#include <string.h>

/* Nordic UART Service 6E400001-B5A3-F393-E0A9-E50E24DCCA9E, little-endian. */
static const uint8_t NUS_UUID_LE[16] = {
    0x9E, 0xCA, 0xDC, 0x24, 0x0E, 0xE5, 0xA9, 0xE0,
    0x93, 0xF3, 0xA3, 0xB5, 0x01, 0x00, 0x40, 0x6E};

/* Walks the 128-bit service UUID lists (0x06 incomplete, 0x07 complete). */
static bool adv_find_128_list(const BleCentralAdvReport* r, const uint8_t** out, uint8_t* out_len) {
    if(bce_adv_find(r->data, r->data_len, 0x07, out, out_len)) return true;
    return bce_adv_find(r->data, r->data_len, 0x06, out, out_len);
}

static bool match_nordic_uart(const BleCentralAdvReport* r) {
    const uint8_t* val = NULL;
    uint8_t vlen = 0;
    if(!adv_find_128_list(r, &val, &vlen)) return false;
    for(uint8_t i = 0; i + 16 <= vlen; i += 16) {
        if(memcmp(&val[i], NUS_UUID_LE, 16) == 0) return true;
    }
    return false;
}

static bool match_findmy_tracker(const BleCentralAdvReport* r) {
    /* Tile: 16-bit service UUID 0xFEED / 0xFEEC. */
    if(bce_adv_has_service16(r, 0xFEED) || bce_adv_has_service16(r, 0xFEEC)) return true;
    /* Apple Find My: manufacturer data, company 0x004C, type byte 0x12. */
    const uint8_t* mfg = NULL;
    uint8_t mlen = 0;
    if(bce_adv_get_mfg_data(r, &mfg, &mlen) && mlen >= 3) {
        if(mfg[0] == 0x4C && mfg[1] == 0x00 && mfg[2] == 0x12) return true;
    }
    /* Google Find My Device Network: service data 0xFEF3. */
    uint16_t sd_uuid = 0;
    const uint8_t* sd = NULL;
    uint8_t sdlen = 0;
    if(bce_adv_get_service_data16(r, &sd_uuid, &sd, &sdlen) && sd_uuid == 0xFEF3) return true;
    return false;
}

static bool match_sig_service(const BleCentralAdvReport* r) {
    static const uint16_t sig[] = {0x180A, 0x180F, 0x1812, 0x180D, 0x1809, 0x1816};
    for(size_t i = 0; i < sizeof(sig) / sizeof(sig[0]); i++) {
        if(bce_adv_has_service16(r, sig[i])) return true;
    }
    return false;
}

/* Any custom 128-bit service -> a likely vendor command endpoint worth probing. */
static bool match_command_endpoint(const BleCentralAdvReport* r) {
    const uint8_t* val = NULL;
    uint8_t vlen = 0;
    return adv_find_128_list(r, &val, &vlen) && vlen >= 16;
}

static bool match_generic(const BleCentralAdvReport* r) {
    (void)r;
    return true;
}

/* Specific -> generic. First match wins. */
static const BceProfile PROFILES[] = {
    {"Nordic UART (UART-over-BLE)", BceClassNordicUart, match_nordic_uart},
    {"Find My / Tile tracker", BceClassFindMyTracker, match_findmy_tracker},
    {"Standard GATT service", BceClassSigService, match_sig_service},
    {"Custom command endpoint", BceClassCommandEndpoint, match_command_endpoint},
    {"Generic BLE device", BceClassGeneric, match_generic},
};

const BceProfile* bce_profile_identify(const BleCentralAdvReport* r) {
    for(size_t i = 0; i < sizeof(PROFILES) / sizeof(PROFILES[0]); i++) {
        if(PROFILES[i].match(r)) return &PROFILES[i];
    }
    return &PROFILES[sizeof(PROFILES) / sizeof(PROFILES[0]) - 1]; /* generic */
}

const char* bce_profile_name_for(const BleCentralAdvReport* r) {
    return bce_profile_identify(r)->name;
}
