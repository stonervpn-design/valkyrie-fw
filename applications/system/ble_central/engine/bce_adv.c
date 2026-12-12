#include "bce_adv.h"
#include <string.h>

bool bce_adv_find(
    const uint8_t* data,
    uint8_t len,
    uint8_t ad_type,
    const uint8_t** out_val,
    uint8_t* out_len) {
    uint8_t i = 0;
    while(i < len) {
        uint8_t rlen = data[i];
        if(rlen == 0) break; /* padding / end of data */
        if((uint16_t)i + 1u + rlen > len) break; /* record runs past the buffer */
        uint8_t type = data[i + 1];
        if(type == ad_type) {
            if(out_val) *out_val = &data[i + 2];
            if(out_len) *out_len = (uint8_t)(rlen - 1);
            return true;
        }
        i = (uint8_t)(i + 1 + rlen);
    }
    return false;
}

bool bce_adv_get_name(const BleCentralAdvReport* r, char* out, size_t out_size) {
    if(!out || out_size == 0) return false;
    const uint8_t* val = NULL;
    uint8_t vlen = 0;
    if(!bce_adv_find(r->data, r->data_len, 0x09, &val, &vlen)) {
        if(!bce_adv_find(r->data, r->data_len, 0x08, &val, &vlen)) return false;
    }
    size_t n = vlen;
    if(n > out_size - 1) n = out_size - 1;
    memcpy(out, val, n);
    out[n] = '\0';
    return true;
}

bool bce_adv_has_service16(const BleCentralAdvReport* r, uint16_t uuid) {
    const uint8_t* val = NULL;
    uint8_t vlen = 0;
    for(uint8_t t = 0x02; t <= 0x03; t++) {
        if(bce_adv_find(r->data, r->data_len, t, &val, &vlen)) {
            for(uint8_t i = 0; i + 1 < vlen; i += 2) {
                uint16_t u = (uint16_t)(val[i] | (val[i + 1] << 8));
                if(u == uuid) return true;
            }
        }
    }
    return false;
}

bool bce_adv_get_mfg_data(const BleCentralAdvReport* r, const uint8_t** out, uint8_t* out_len) {
    return bce_adv_find(r->data, r->data_len, 0xFF, out, out_len);
}

bool bce_adv_get_service_data16(
    const BleCentralAdvReport* r,
    uint16_t* out_uuid,
    const uint8_t** out,
    uint8_t* out_len) {
    const uint8_t* val = NULL;
    uint8_t vlen = 0;
    if(!bce_adv_find(r->data, r->data_len, 0x16, &val, &vlen)) return false;
    if(vlen < 2) return false;
    if(out_uuid) *out_uuid = (uint16_t)(val[0] | (val[1] << 8));
    if(out) *out = val + 2;
    if(out_len) *out_len = (uint8_t)(vlen - 2);
    return true;
}
