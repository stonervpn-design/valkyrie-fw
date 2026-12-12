#include "bce_model.h"
#include <stdlib.h>
#include <string.h>

struct BceCharacteristic {
    uint16_t value_handle;
    uint16_t cccd_handle;
    uint8_t props;
    uint8_t uuid[BCE_UUID_MAX];
    uint8_t uuid_len;
    uint8_t value[BCE_CHAR_VALUE_MAX];
    uint8_t value_len;
};

struct BceService {
    uint16_t start;
    uint16_t end;
    uint8_t uuid[BCE_UUID_MAX];
    uint8_t uuid_len;
    BceCharacteristic** chars;
    size_t char_count;
    size_t char_cap;
};

struct BceDevice {
    uint8_t addr[6];
    uint8_t addr_type;
    BceService** services;
    size_t service_count;
    size_t service_cap;
};

static void copy_uuid(uint8_t* dst, uint8_t* dst_len, const uint8_t* uuid, uint8_t uuid_len) {
    if(uuid_len > BCE_UUID_MAX) uuid_len = BCE_UUID_MAX;
    memcpy(dst, uuid, uuid_len);
    *dst_len = uuid_len;
}

BceDevice* bce_device_alloc(const uint8_t addr[6], uint8_t addr_type) {
    BceDevice* d = calloc(1, sizeof(BceDevice));
    if(!d) return NULL;
    memcpy(d->addr, addr, 6);
    d->addr_type = addr_type;
    return d;
}

static void service_free(BceService* s) {
    for(size_t i = 0; i < s->char_count; i++) free(s->chars[i]);
    free(s->chars);
    free(s);
}

void bce_device_free(BceDevice* d) {
    if(!d) return;
    for(size_t i = 0; i < d->service_count; i++) service_free(d->services[i]);
    free(d->services);
    free(d);
}

const uint8_t* bce_device_addr(const BceDevice* d) {
    return d->addr;
}
uint8_t bce_device_addr_type(const BceDevice* d) {
    return d->addr_type;
}

BceService* bce_device_add_service(
    BceDevice* d,
    uint16_t start,
    uint16_t end,
    const uint8_t* uuid,
    uint8_t uuid_len) {
    if(d->service_count == d->service_cap) {
        size_t cap = d->service_cap ? d->service_cap * 2 : 4;
        BceService** grown = realloc(d->services, cap * sizeof(BceService*));
        if(!grown) return NULL;
        d->services = grown;
        d->service_cap = cap;
    }
    BceService* s = calloc(1, sizeof(BceService));
    if(!s) return NULL;
    s->start = start;
    s->end = end;
    copy_uuid(s->uuid, &s->uuid_len, uuid, uuid_len);
    d->services[d->service_count++] = s;
    return s;
}

size_t bce_device_service_count(const BceDevice* d) {
    return d->service_count;
}
BceService* bce_device_service_at(const BceDevice* d, size_t i) {
    return i < d->service_count ? d->services[i] : NULL;
}

uint16_t bce_service_start(const BceService* s) {
    return s->start;
}
uint16_t bce_service_end(const BceService* s) {
    return s->end;
}
const uint8_t* bce_service_uuid(const BceService* s, uint8_t* out_len) {
    if(out_len) *out_len = s->uuid_len;
    return s->uuid;
}

BceCharacteristic* bce_service_add_char(
    BceService* s,
    uint16_t value_handle,
    uint8_t props,
    const uint8_t* uuid,
    uint8_t uuid_len) {
    if(s->char_count == s->char_cap) {
        size_t cap = s->char_cap ? s->char_cap * 2 : 4;
        BceCharacteristic** grown = realloc(s->chars, cap * sizeof(BceCharacteristic*));
        if(!grown) return NULL;
        s->chars = grown;
        s->char_cap = cap;
    }
    BceCharacteristic* c = calloc(1, sizeof(BceCharacteristic));
    if(!c) return NULL;
    c->value_handle = value_handle;
    c->props = props;
    copy_uuid(c->uuid, &c->uuid_len, uuid, uuid_len);
    s->chars[s->char_count++] = c;
    return c;
}

size_t bce_service_char_count(const BceService* s) {
    return s->char_count;
}
BceCharacteristic* bce_service_char_at(const BceService* s, size_t i) {
    return i < s->char_count ? s->chars[i] : NULL;
}

uint16_t bce_char_value_handle(const BceCharacteristic* c) {
    return c->value_handle;
}
uint8_t bce_char_props(const BceCharacteristic* c) {
    return c->props;
}
const uint8_t* bce_char_uuid(const BceCharacteristic* c, uint8_t* out_len) {
    if(out_len) *out_len = c->uuid_len;
    return c->uuid;
}
uint16_t bce_char_cccd_handle(const BceCharacteristic* c) {
    return c->cccd_handle;
}
void bce_char_set_cccd(BceCharacteristic* c, uint16_t cccd_handle) {
    c->cccd_handle = cccd_handle;
}

void bce_char_set_value(BceCharacteristic* c, const uint8_t* data, uint8_t len) {
    if(len > BCE_CHAR_VALUE_MAX) len = BCE_CHAR_VALUE_MAX;
    memcpy(c->value, data, len);
    c->value_len = len;
}
const uint8_t* bce_char_value(const BceCharacteristic* c, uint8_t* out_len) {
    if(out_len) *out_len = c->value_len;
    return c->value;
}
