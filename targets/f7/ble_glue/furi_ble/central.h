#pragma once

/* BLE central / GATT-client for Valkyrie (2026-11-25).
 *
 * Flipper's stock BLE is peripheral-only; this adds a GAP-central role so the
 * Flipper can scan for and connect to a peripheral (e.g. a Chameleon Ultra's
 * Nordic-UART service) directly, with no ESP32 bridge. It registers its OWN
 * observer with the BLE event dispatcher, so the existing peripheral gap.c is
 * untouched: central events are consumed (Ack) only while WE initiated them.
 *
 * REQUIRES the FULL STM32WB BLE coprocessor stack (the default "light" stack is
 * peripheral-only and cannot scan/connect as a central).
 *
 * This is increment 1 (scan + connect). GATT-client discovery / subscribe /
 * write land in central_gatt.* ; the Chameleon NUS client sits on top. */

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Called for each advertising report whose advertised 128-bit service UUID
 * matches the one passed to ble_central_scan_start(). bdaddr is little-endian
 * (as on air); pass it straight back to ble_central_connect(). */
typedef void (*BleCentralScanCallback)(
    const uint8_t bdaddr[6],
    uint8_t addr_type,
    int8_t rssi,
    void* context);

/* connected=true with a valid conn_handle on link-up; connected=false on link
 * loss / failed connect. */
typedef void (*BleCentralConnectCallback)(bool connected, uint16_t conn_handle, void* context);

/* Register the central observer with the BLE event dispatcher. Safe to call
 * once BLE is up. Returns false if already initialised. */
bool ble_central_init(void);

/* Unregister and clear state (stops any scan, drops any connection). */
void ble_central_deinit(void);

/* Start active scanning, reporting only peripherals advertising
 * service_uuid128_le (16 bytes, little-endian byte order as carried on air). */
bool ble_central_scan_start(
    const uint8_t service_uuid128_le[16],
    BleCentralScanCallback callback,
    void* context);

bool ble_central_scan_stop(void);

/* Connect to a peripheral found by the scan. Scanning is stopped first (the WB
 * stack cannot scan and initiate at once). */
bool ble_central_connect(
    const uint8_t bdaddr[6],
    uint8_t addr_type,
    BleCentralConnectCallback callback,
    void* context);

bool ble_central_disconnect(void);

/* Current connection handle, or 0 when not connected. Used by the GATT-client
 * layer to issue discovery / read / write on the active link. */
uint16_t ble_central_connection_handle(void);

bool ble_central_is_connected(void);

#ifdef __cplusplus
}
#endif
