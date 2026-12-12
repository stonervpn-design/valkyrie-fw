#pragma once

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <furi_ble/central.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Pure helpers for walking BLE advertising/scan-response payloads. Advertising
 * data is a series of [length][type][value] records (length counts type+value).
 * All bounds arithmetic lives here; no furi / stack deps so it is host-testable. */

/* Finds the first AD record of `ad_type` in `data[0..len)`. On success sets
 * *out_val to the value bytes and *out_len to their count (record length - 1).
 * Stops safely at a zero-length record or a record that runs past `len`. */
bool bce_adv_find(
    const uint8_t* data,
    uint8_t len,
    uint8_t ad_type,
    const uint8_t** out_val,
    uint8_t* out_len);

/* Complete (0x09) or shortened (0x08) local name into `out` (NUL-terminated,
 * truncated to out_size). Returns false if neither record is present. */
bool bce_adv_get_name(const BleCentralAdvReport* r, char* out, size_t out_size);

/* True if `uuid` appears in a 16-bit service UUID list (0x02 incomplete or
 * 0x03 complete). */
bool bce_adv_has_service16(const BleCentralAdvReport* r, uint16_t uuid);

/* Manufacturer-specific data (0xFF). */
bool bce_adv_get_mfg_data(const BleCentralAdvReport* r, const uint8_t** out, uint8_t* out_len);

/* 16-bit service data (0x16): out_uuid gets the UUID, out and out_len the bytes
 * after it. Returns false if absent or malformed (fewer than 2 value bytes). */
bool bce_adv_get_service_data16(
    const BleCentralAdvReport* r,
    uint16_t* out_uuid,
    const uint8_t** out,
    uint8_t* out_len);

#ifdef __cplusplus
}
#endif
