#include "central.h"
#include "event_dispatcher.h"

#include "../app_common.h"
#include <ble/ble.h>
#include <furi.h>
#include <furi_hal.h>
#include <string.h>

#define TAG "BleCentral"

/* conservative GAP-central timing (units of 0.625ms scan, 1.25ms conn) */
#define CENTRAL_SCAN_INTERVAL 0x0010 // 10 ms
#define CENTRAL_SCAN_WINDOW   0x0010 // 10 ms
#define CENTRAL_CONN_INT_MIN  0x0006 // 7.5 ms
#define CENTRAL_CONN_INT_MAX  0x0028 // 50 ms
#define CENTRAL_CONN_LATENCY  0x0000
#define CENTRAL_CONN_TIMEOUT  0x00C8 // 2 s
#define CENTRAL_OWN_ADDR_TYPE 0x00U // public

typedef enum {
    BleCentralIdle,
    BleCentralScanning,
    BleCentralConnecting,
    BleCentralConnected,
} BleCentralState;

typedef struct {
    GapSvcEventHandler* handler;
    BleCentralState state;
    uint16_t conn_handle;

    uint8_t target_uuid[16];
    BleCentralScanCallback scan_cb;
    void* scan_ctx;

    BleCentralConnectCallback connect_cb;
    void* connect_ctx;
} BleCentral;

static BleCentral* central = NULL;

/* Walk the AD structures in an advertising payload; true if the target 128-bit
 * service UUID appears in a complete(0x07)/incomplete(0x06) 128-bit UUID list. */
static bool ble_central_adv_has_service(const uint8_t* data, uint8_t len, const uint8_t uuid[16]) {
    uint8_t i = 0;
    while(i + 1 < len) {
        uint8_t ad_len = data[i];
        if(ad_len == 0 || (i + 1 + ad_len) > len) break;
        uint8_t ad_type = data[i + 1];
        const uint8_t* ad_val = &data[i + 2];
        uint8_t ad_val_len = ad_len - 1;
        if((ad_type == 0x06 || ad_type == 0x07) && (ad_val_len % 16 == 0)) {
            for(uint8_t off = 0; off + 16 <= ad_val_len; off += 16) {
                if(memcmp(&ad_val[off], uuid, 16) == 0) return true;
            }
        }
        i += ad_len + 1;
    }
    return false;
}

static void ble_central_handle_adv_report(const uint8_t* report_block, uint8_t num_reports) {
    const uint8_t* p = report_block;
    for(uint8_t r = 0; r < num_reports; r++) {
        uint8_t event_type = p[0];
        uint8_t addr_type = p[1];
        const uint8_t* addr = &p[2];
        uint8_t data_len = p[8];
        const uint8_t* data = &p[9];
        int8_t rssi = (int8_t)data[data_len];
        UNUSED(event_type);

        if(central->scan_cb &&
           ble_central_adv_has_service(data, data_len, central->target_uuid)) {
            central->scan_cb(addr, addr_type, rssi, central->scan_ctx);
        }
        p = data + data_len + 1; // advance past this report (RSSI byte included)
    }
}

static BleEventAckStatus ble_central_event_handler(void* event, void* context) {
    UNUSED(context);
    hci_event_pckt* event_pckt = (hci_event_pckt*)((hci_uart_pckt*)event)->data;
    BleEventAckStatus ack = BleEventNotAck; // default: let gap.c see it too

    switch(event_pckt->evt) {
    case HCI_LE_META_EVT_CODE: {
        evt_le_meta_event* meta = (evt_le_meta_event*)event_pckt->data;
        switch(meta->subevent) {
        case HCI_LE_ADVERTISING_REPORT_SUBEVT_CODE:
            if(central->state == BleCentralScanning) {
                // meta->data: [Num_Reports][reports...]
                ble_central_handle_adv_report(&meta->data[1], meta->data[0]);
                ack = BleEventAckFlowEnable; // scan reports are ours; consume
            }
            break;

        case HCI_LE_CONNECTION_COMPLETE_SUBEVT_CODE:
        case HCI_LE_ENHANCED_CONNECTION_COMPLETE_SUBEVT_CODE:
            // Only consume (and claim) the link when WE initiated it, so the
            // peripheral gap.c state machine is never corrupted by our connect.
            if(central->state == BleCentralConnecting) {
                hci_le_connection_complete_event_rp0* cc =
                    (hci_le_connection_complete_event_rp0*)meta->data;
                if(cc->Status == 0x00) {
                    central->conn_handle = cc->Connection_Handle;
                    central->state = BleCentralConnected;
                    FURI_LOG_I(TAG, "Central connected, handle 0x%04X", cc->Connection_Handle);
                    if(central->connect_cb)
                        central->connect_cb(true, cc->Connection_Handle, central->connect_ctx);
                } else {
                    central->state = BleCentralIdle;
                    FURI_LOG_E(TAG, "Central connect failed, status 0x%02X", cc->Status);
                    if(central->connect_cb) central->connect_cb(false, 0, central->connect_ctx);
                }
                ack = BleEventAckFlowEnable; // consume: do not let gap.c treat as peripheral
            }
            break;

        default:
            break;
        }
    } break;

    case HCI_DISCONNECTION_COMPLETE_EVT_CODE: {
        hci_disconnection_complete_event_rp0* dc =
            (hci_disconnection_complete_event_rp0*)event_pckt->data;
        if((central->state == BleCentralConnected) &&
           (dc->Connection_Handle == central->conn_handle)) {
            FURI_LOG_I(TAG, "Central disconnected (reason 0x%02X)", dc->Reason);
            central->conn_handle = 0;
            central->state = BleCentralIdle;
            if(central->connect_cb) central->connect_cb(false, 0, central->connect_ctx);
            ack = BleEventAckFlowEnable; // our link; consume
        }
    } break;

    default:
        break;
    }

    return ack;
}

bool ble_central_init(void) {
    if(central) return false;
    central = malloc(sizeof(BleCentral));
    memset(central, 0, sizeof(BleCentral));
    central->state = BleCentralIdle;
    central->handler = ble_event_dispatcher_register_svc_handler(ble_central_event_handler, NULL);
    return true;
}

void ble_central_deinit(void) {
    if(!central) return;
    if(central->state == BleCentralScanning) ble_central_scan_stop();
    if(central->state == BleCentralConnected) ble_central_disconnect();
    if(central->handler) ble_event_dispatcher_unregister_svc_handler(central->handler);
    free(central);
    central = NULL;
}

bool ble_central_scan_start(
    const uint8_t service_uuid128_le[16],
    BleCentralScanCallback callback,
    void* context) {
    if(!central || central->state == BleCentralConnecting) return false;
    memcpy(central->target_uuid, service_uuid128_le, 16);
    central->scan_cb = callback;
    central->scan_ctx = context;

    tBleStatus st = hci_le_set_scan_parameters(
        0x01, // active scan
        CENTRAL_SCAN_INTERVAL,
        CENTRAL_SCAN_WINDOW,
        CENTRAL_OWN_ADDR_TYPE,
        0x00); // accept all
    if(st != BLE_STATUS_SUCCESS) {
        FURI_LOG_E(TAG, "set_scan_parameters failed 0x%02X", st);
        return false;
    }
    st = hci_le_set_scan_enable(0x01, 0x00); // enable, no duplicate filtering
    if(st != BLE_STATUS_SUCCESS) {
        FURI_LOG_E(TAG, "set_scan_enable failed 0x%02X", st);
        return false;
    }
    central->state = BleCentralScanning;
    return true;
}

bool ble_central_scan_stop(void) {
    if(!central) return false;
    hci_le_set_scan_enable(0x00, 0x00);
    if(central->state == BleCentralScanning) central->state = BleCentralIdle;
    central->scan_cb = NULL;
    return true;
}

bool ble_central_connect(
    const uint8_t bdaddr[6],
    uint8_t addr_type,
    BleCentralConnectCallback callback,
    void* context) {
    if(!central || central->state == BleCentralConnected) return false;
    // the WB stack cannot scan and initiate a connection simultaneously
    if(central->state == BleCentralScanning) ble_central_scan_stop();

    central->connect_cb = callback;
    central->connect_ctx = context;
    central->state = BleCentralConnecting;

    tBleStatus st = aci_gap_create_connection(
        CENTRAL_SCAN_INTERVAL,
        CENTRAL_SCAN_WINDOW,
        addr_type,
        bdaddr,
        CENTRAL_OWN_ADDR_TYPE,
        CENTRAL_CONN_INT_MIN,
        CENTRAL_CONN_INT_MAX,
        CENTRAL_CONN_LATENCY,
        CENTRAL_CONN_TIMEOUT,
        0x0000,
        0x0000);
    if(st != BLE_STATUS_SUCCESS) {
        FURI_LOG_E(TAG, "create_connection failed 0x%02X", st);
        central->state = BleCentralIdle;
        return false;
    }
    return true;
}

bool ble_central_disconnect(void) {
    if(!central || central->state != BleCentralConnected) return false;
    aci_gap_terminate(central->conn_handle, 0x13); // remote user terminated
    return true;
}

uint16_t ble_central_connection_handle(void) {
    return (central && central->state == BleCentralConnected) ? central->conn_handle : 0;
}

bool ble_central_is_connected(void) {
    return central && central->state == BleCentralConnected;
}
