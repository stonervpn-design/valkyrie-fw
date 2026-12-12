#pragma once

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Pure, furi-free dictionary of common Bluetooth SIG GATT UUIDs plus value
 * decoders for the well-known characteristics. Lets the app explain what each
 * service/characteristic on a peer is and what its value means. Host-testable. */

/* Human name for a service / characteristic UUID, or NULL if not in the
 * curated dictionary (e.g. vendor-specific 128-bit UUIDs). */
const char* bce_gatt_service_name(const uint8_t* uuid, uint8_t len);
const char* bce_gatt_char_name(const uint8_t* uuid, uint8_t len);

/* One-line plain-English meaning, or NULL if unknown. */
const char* bce_gatt_service_meaning(const uint8_t* uuid, uint8_t len);
const char* bce_gatt_char_meaning(const uint8_t* uuid, uint8_t len);

/* Decodes a known characteristic's raw value into human text (e.g. battery
 * "91%", appearance "Phone", a device-info string, PnP IDs). Returns true and
 * fills `out` (NUL-terminated, truncated to out_size) when it recognizes the
 * characteristic; false otherwise (caller should fall back to hex/ascii). */
bool bce_gatt_decode_value(
    const uint8_t* char_uuid,
    uint8_t uuid_len,
    const uint8_t* val,
    uint8_t val_len,
    char* out,
    size_t out_size);

#ifdef __cplusplus
}
#endif
