#pragma once

#include <furi.h>
#include "bce_model.h"
#include "../profiles/bce_profiles.h"

#ifdef __cplusplus
extern "C" {
#endif

/* UI-thread-safe wrapper over furi_ble/central.h. Owns a worker thread that
 * serialises the blocking GATT procedures, buffers scan/notify events from the
 * BLE event thread, and models one connected peer as a BceDevice tree. */

typedef struct BceEngine BceEngine;

typedef enum {
    BceEvtScanUpdated, /* scan list changed */
    BceEvtConnected, /* link up, before enumeration */
    BceEvtConnectFailed, /* connect/MTU failed (see last_status) */
    BceEvtEnumerated, /* device tree ready */
    BceEvtDisconnected,
    BceEvtOpDone, /* read/write/subscribe/unsubscribe finished */
    BceEvtNotify, /* a notification was appended to the log */
    BceEvtVulnReadDone, /* vuln-hunt read-all swept every readable char */
    BceEvtVulnProbeDone, /* vuln-hunt active probe finished */
} BceEngineEvent;

/* Fired from the worker or BLE event thread; the app impl must only hop to the
 * GUI thread (e.g. view_dispatcher_send_custom_event), never block. */
typedef void (*BceEngineEventCb)(BceEngineEvent evt, void* ctx);

typedef struct {
    uint8_t addr[6];
    uint8_t addr_type;
    int8_t rssi;
    char name[32];
    const char* profile_name;
    BceProfileClass profile_class;
} BceScanEntry;

typedef struct {
    uint16_t handle;
    uint8_t len;
    uint8_t data[BCE_CHAR_VALUE_MAX];
} BceNotifyEntry;

BceEngine* bce_engine_alloc(void);
void bce_engine_free(BceEngine* e);
void bce_engine_set_event_cb(BceEngine* e, BceEngineEventCb cb, void* ctx);

/* True only on the Full BLE radio stack. */
bool bce_engine_stack_ok(void);
uint8_t bce_engine_last_status(BceEngine* e);

/* Scan (stops advertising on first start; restored at free). */
void bce_engine_scan_start(BceEngine* e);
void bce_engine_scan_stop(BceEngine* e);
size_t bce_engine_scan_count(BceEngine* e);
bool bce_engine_scan_at(BceEngine* e, size_t i, BceScanEntry* out);
void bce_engine_scan_clear(BceEngine* e);

/* Connection + enumeration (async; results via event cb). */
void bce_engine_connect(BceEngine* e, const uint8_t addr[6], uint8_t addr_type);
void bce_engine_disconnect(BceEngine* e);
bool bce_engine_is_connected(BceEngine* e);
/* The built tree; valid between BceEvtEnumerated and BceEvtDisconnected. */
const BceDevice* bce_engine_device(BceEngine* e);

/* GATT ops (async; BceEvtOpDone on completion). A read stores the value into
 * the matching characteristic in the device tree. */
void bce_engine_read(BceEngine* e, uint16_t value_handle);
void bce_engine_write(
    BceEngine* e,
    uint16_t value_handle,
    const uint8_t* data,
    uint8_t len,
    bool with_response);
/* Resolves the CCCD from value_handle if not already known, then (un)subscribes. */
void bce_engine_subscribe(BceEngine* e, uint16_t value_handle);
void bce_engine_unsubscribe(BceEngine* e, uint16_t value_handle);

/* Notification log. */
size_t bce_engine_notify_count(BceEngine* e);
bool bce_engine_notify_at(BceEngine* e, size_t i, BceNotifyEntry* out);
void bce_engine_notify_clear(BceEngine* e);

/* Vuln hunt. read_all blocking-reads every readable char into the tree, then
 * fires BceEvtVulnReadDone. probe round-trip-writes the EXACT cached bytes of
 * every writable char (idempotent) to confirm auth-free write access, recording
 * the handles that accepted the write, then fires BceEvtVulnProbeDone. */
void bce_engine_vuln_read_all(BceEngine* e);
void bce_engine_vuln_probe(BceEngine* e);
size_t bce_engine_vuln_confirmed_count(BceEngine* e);
bool bce_engine_vuln_confirmed(BceEngine* e, size_t i, uint16_t* handle);

#ifdef __cplusplus
}
#endif
