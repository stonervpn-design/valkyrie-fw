#pragma once

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Pure, furi-free GATT-tree model for one connected BLE peer: a device owns
 * services, each service owns characteristics, each characteristic caches its
 * last-read value. Plain C so it is host-unit-testable; no furi / stack deps. */

#define BCE_CHAR_VALUE_MAX 244 /* CFG_BLE_MAX_ATT_MTU(247) - 3 ATT header */
#define BCE_UUID_MAX       16

typedef struct BceDevice BceDevice;
typedef struct BceService BceService;
typedef struct BceCharacteristic BceCharacteristic;

BceDevice* bce_device_alloc(const uint8_t addr[6], uint8_t addr_type);
void bce_device_free(BceDevice* d);

/* Device metadata accessors (set at alloc; name/rssi are optional extras). */
const uint8_t* bce_device_addr(const BceDevice* d);
uint8_t bce_device_addr_type(const BceDevice* d);

BceService*
    bce_device_add_service(BceDevice* d, uint16_t start, uint16_t end, const uint8_t* uuid, uint8_t uuid_len);
size_t bce_device_service_count(const BceDevice* d);
BceService* bce_device_service_at(const BceDevice* d, size_t i);

uint16_t bce_service_start(const BceService* s);
uint16_t bce_service_end(const BceService* s);
const uint8_t* bce_service_uuid(const BceService* s, uint8_t* out_len);

BceCharacteristic* bce_service_add_char(
    BceService* s,
    uint16_t value_handle,
    uint8_t props,
    const uint8_t* uuid,
    uint8_t uuid_len);
size_t bce_service_char_count(const BceService* s);
BceCharacteristic* bce_service_char_at(const BceService* s, size_t i);

uint16_t bce_char_value_handle(const BceCharacteristic* c);
uint8_t bce_char_props(const BceCharacteristic* c);
const uint8_t* bce_char_uuid(const BceCharacteristic* c, uint8_t* out_len);
uint16_t bce_char_cccd_handle(const BceCharacteristic* c);
void bce_char_set_cccd(BceCharacteristic* c, uint16_t cccd_handle);

/* Caches the characteristic's value, truncating to BCE_CHAR_VALUE_MAX. */
void bce_char_set_value(BceCharacteristic* c, const uint8_t* data, uint8_t len);
/* Returns the cached value and writes its length to *out_len. */
const uint8_t* bce_char_value(const BceCharacteristic* c, uint8_t* out_len);

#ifdef __cplusplus
}
#endif
