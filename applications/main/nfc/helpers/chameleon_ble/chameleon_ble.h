#pragma once
#include "chameleon_frame.h"
#include <stdint.h>
#include <stdbool.h>

// BLE central transport for a Chameleon Ultra over its Nordic UART Service.
// Requires the Full BLE radio stack (furi_hal_bt_is_central_supported()).
// One command is in flight at a time; call from the app thread, not the BLE
// event thread.

typedef struct ChameleonBle ChameleonBle;

ChameleonBle* chameleon_ble_alloc(void);
void chameleon_ble_free(ChameleonBle* c);

// Connect to a peer by address, negotiate MTU, discover the NUS RX/TX
// characteristics and subscribe to notifications. The caller handles scanning
// (ble_central_scan_*) and passes the chosen address here.
bool chameleon_ble_connect(
    ChameleonBle* c,
    const uint8_t addr[6],
    uint8_t addr_type,
    uint32_t timeout_ms);

void chameleon_ble_disconnect(ChameleonBle* c);
bool chameleon_ble_is_connected(const ChameleonBle* c);

// Send a command and wait for its response frame (reassembled across
// notifications). Returns true only on a well-formed response whose cmd echoes
// the request; *out_status is the Chameleon status word (0x0068 = success).
// resp/resp_len may be NULL if the response data is not needed.
bool chameleon_ble_exchange(
    ChameleonBle* c,
    uint16_t cmd,
    const uint8_t* req,
    uint16_t req_len,
    uint16_t* out_status,
    uint8_t* resp,
    uint16_t resp_cap,
    uint16_t* resp_len,
    uint32_t timeout_ms);
