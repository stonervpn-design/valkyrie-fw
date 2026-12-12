#include "bce_engine.h"
#include "bce_adv.h"
#include "../profiles/bce_profiles.h"

#include <furi_hal_bt.h>
#include <furi_ble/central.h>
#include <string.h>

#define TAG "BceEngine"

#define BCE_SCAN_MAX   64
#define BCE_NOTIFY_MAX 64

#define BCE_CONNECT_TIMEOUT_MS 10000
#define BCE_MTU_TIMEOUT_MS     3000
#define BCE_ENUM_TIMEOUT_MS    5000
#define BCE_OP_TIMEOUT_MS      3000

typedef enum {
    CmdConnect,
    CmdDisconnect,
    CmdRead,
    CmdWrite,
    CmdSubscribe,
    CmdUnsubscribe,
    CmdScanStart,
    CmdScanStop,
    CmdVulnReadAll,
    CmdVulnProbe,
    CmdStop,
} BceCmdType;

typedef struct {
    BceCmdType type;
    uint8_t addr[6];
    uint8_t addr_type;
    uint16_t handle;
    uint8_t data[BCE_CHAR_VALUE_MAX];
    uint8_t len;
    bool with_response;
} BceCmd;

struct BceEngine {
    FuriThread* worker;
    FuriMessageQueue* cmd_queue;

    BceEngineEventCb event_cb;
    void* event_ctx;

    FuriMutex* scan_mutex;
    BceScanEntry scan[BCE_SCAN_MAX];
    size_t scan_count;
    bool scanning;
    bool advertising_stopped;

    FuriMutex* device_mutex;
    BceDevice* device;
    BceService* enum_service; /* target during characteristic enumeration */

    FuriMutex* notify_mutex;
    BceNotifyEntry notify[BCE_NOTIFY_MAX];
    size_t notify_count;

    uint16_t vuln_confirmed[32];
    size_t vuln_confirmed_count;

    uint8_t last_status;
    bool connected;
};

static void bce_fire(BceEngine* e, BceEngineEvent evt) {
    if(e->event_cb) e->event_cb(evt, e->event_ctx);
}

/* ---- model lookup helpers (worker thread) ---- */

static BceCharacteristic* find_char(BceEngine* e, uint16_t value_handle, uint16_t* out_service_end) {
    if(!e->device) return NULL;
    for(size_t si = 0; si < bce_device_service_count(e->device); si++) {
        BceService* s = bce_device_service_at(e->device, si);
        for(size_t ci = 0; ci < bce_service_char_count(s); ci++) {
            BceCharacteristic* c = bce_service_char_at(s, ci);
            if(bce_char_value_handle(c) == value_handle) {
                if(out_service_end) *out_service_end = bce_service_end(s);
                return c;
            }
        }
    }
    return NULL;
}

/* ---- BLE event-thread callbacks (short, non-blocking) ---- */

static void scan_cb(const BleCentralAdvReport* report, void* ctx) {
    BceEngine* e = ctx;
    furi_mutex_acquire(e->scan_mutex, FuriWaitForever);
    /* find existing by address */
    size_t idx = e->scan_count;
    for(size_t i = 0; i < e->scan_count; i++) {
        if(memcmp(e->scan[i].addr, report->addr, 6) == 0) {
            idx = i;
            break;
        }
    }
    if(idx == e->scan_count) {
        if(e->scan_count >= BCE_SCAN_MAX) {
            furi_mutex_release(e->scan_mutex);
            return;
        }
        memset(&e->scan[idx], 0, sizeof(BceScanEntry));
        memcpy(e->scan[idx].addr, report->addr, 6);
        e->scan[idx].addr_type = report->addr_type;
        e->scan_count++;
    }
    BceScanEntry* ent = &e->scan[idx];
    ent->rssi = report->rssi;
    char name[32];
    if(bce_adv_get_name(report, name, sizeof(name))) {
        strncpy(ent->name, name, sizeof(ent->name) - 1);
        ent->name[sizeof(ent->name) - 1] = '\0';
    }
    /* keep the most specific profile seen across primary + scan-rsp */
    const BceProfile* prof = bce_profile_identify(report);
    if(!ent->profile_name || ent->profile_class == BceClassGeneric) {
        ent->profile_name = prof->name;
        ent->profile_class = prof->klass;
    }
    furi_mutex_release(e->scan_mutex);
    bce_fire(e, BceEvtScanUpdated);
}

static void notify_cb(uint16_t handle, const uint8_t* data, uint16_t len, void* ctx) {
    BceEngine* e = ctx;
    furi_mutex_acquire(e->notify_mutex, FuriWaitForever);
    if(e->notify_count < BCE_NOTIFY_MAX) {
        BceNotifyEntry* n = &e->notify[e->notify_count++];
        n->handle = handle;
        n->len = len > BCE_CHAR_VALUE_MAX ? BCE_CHAR_VALUE_MAX : (uint8_t)len;
        memcpy(n->data, data, n->len);
    }
    furi_mutex_release(e->notify_mutex);
    bce_fire(e, BceEvtNotify);
}

static void svc_cb(
    uint16_t start_handle,
    uint16_t end_handle,
    const uint8_t* uuid,
    uint8_t uuid_len,
    void* ctx) {
    BceEngine* e = ctx;
    furi_mutex_acquire(e->device_mutex, FuriWaitForever);
    if(e->device) bce_device_add_service(e->device, start_handle, end_handle, uuid, uuid_len);
    furi_mutex_release(e->device_mutex);
}

static void chr_cb(uint16_t value_handle, uint8_t properties, const uint8_t* uuid, uint8_t uuid_len, void* ctx) {
    BceEngine* e = ctx;
    furi_mutex_acquire(e->device_mutex, FuriWaitForever);
    if(e->enum_service) bce_service_add_char(e->enum_service, value_handle, properties, uuid, uuid_len);
    furi_mutex_release(e->device_mutex);
}

/* ---- worker-thread command handlers ---- */

static void do_connect(BceEngine* e, const uint8_t* addr, uint8_t addr_type) {
    bce_engine_notify_clear(e); /* fresh peer: drop any prior device's notifications */
    if(!ble_central_connect(addr, addr_type, BCE_CONNECT_TIMEOUT_MS)) {
        e->last_status = ble_central_last_status();
        bce_fire(e, BceEvtConnectFailed);
        return;
    }
    e->connected = true;
    bce_fire(e, BceEvtConnected);

    ble_central_exchange_mtu(BCE_MTU_TIMEOUT_MS); /* best-effort */

    furi_mutex_acquire(e->device_mutex, FuriWaitForever);
    if(e->device) {
        bce_device_free(e->device);
        e->device = NULL;
    }
    e->device = bce_device_alloc(addr, addr_type);
    furi_mutex_release(e->device_mutex);

    ble_central_enumerate_services(svc_cb, e, BCE_ENUM_TIMEOUT_MS);

    size_t n = bce_device_service_count(e->device);
    for(size_t i = 0; i < n; i++) {
        BceService* s = bce_device_service_at(e->device, i);
        e->enum_service = s;
        ble_central_enumerate_characteristics(
            bce_service_start(s), bce_service_end(s), chr_cb, e, BCE_ENUM_TIMEOUT_MS);
    }
    e->enum_service = NULL;
    bce_fire(e, BceEvtEnumerated);
}

static void do_disconnect(BceEngine* e) {
    ble_central_disconnect();
    e->connected = false;
    bce_fire(e, BceEvtDisconnected);
}

static void do_read(BceEngine* e, uint16_t handle) {
    uint8_t buf[BCE_CHAR_VALUE_MAX];
    uint8_t len = 0;
    if(ble_central_read(handle, buf, sizeof(buf), &len, BCE_OP_TIMEOUT_MS)) {
        furi_mutex_acquire(e->device_mutex, FuriWaitForever);
        BceCharacteristic* c = find_char(e, handle, NULL);
        if(c) bce_char_set_value(c, buf, len);
        furi_mutex_release(e->device_mutex);
    } else {
        e->last_status = ble_central_last_status();
    }
    bce_fire(e, BceEvtOpDone);
}

static void do_write(BceEngine* e, uint16_t handle, const uint8_t* data, uint8_t len, bool wr) {
    if(!ble_central_write(handle, data, len, wr, BCE_OP_TIMEOUT_MS)) {
        e->last_status = ble_central_last_status();
    }
    bce_fire(e, BceEvtOpDone);
}

static void do_sub(BceEngine* e, uint16_t value_handle, bool enable) {
    if(enable) bce_engine_notify_clear(e); /* focus the log on this characteristic */
    furi_mutex_acquire(e->device_mutex, FuriWaitForever);
    uint16_t service_end = 0;
    BceCharacteristic* c = find_char(e, value_handle, &service_end);
    uint16_t cccd = c ? bce_char_cccd_handle(c) : 0;
    furi_mutex_release(e->device_mutex);

    if(c && cccd == 0) {
        if(ble_central_find_cccd(value_handle, service_end, &cccd, BCE_OP_TIMEOUT_MS) && cccd) {
            furi_mutex_acquire(e->device_mutex, FuriWaitForever);
            bce_char_set_cccd(c, cccd);
            furi_mutex_release(e->device_mutex);
        }
    }
    if(cccd) {
        bool ok = enable ? ble_central_subscribe(cccd, BCE_OP_TIMEOUT_MS) :
                           ble_central_unsubscribe(cccd, BCE_OP_TIMEOUT_MS);
        if(!ok) e->last_status = ble_central_last_status();
    }
    bce_fire(e, BceEvtOpDone);
}

static void do_vuln_read_all(BceEngine* e) {
    uint16_t handles[64];
    size_t hc = 0;
    furi_mutex_acquire(e->device_mutex, FuriWaitForever);
    if(e->device) {
        for(size_t si = 0; si < bce_device_service_count(e->device); si++) {
            BceService* s = bce_device_service_at(e->device, si);
            for(size_t ci = 0; ci < bce_service_char_count(s); ci++) {
                BceCharacteristic* c = bce_service_char_at(s, ci);
                if((bce_char_props(c) & 0x02) && hc < 64) handles[hc++] = bce_char_value_handle(c);
            }
        }
    }
    furi_mutex_release(e->device_mutex);

    /* buffer on the heap: this runs on the worker thread and descends into the
     * deep ble_central_read call chain, so keep the stack frame tiny. */
    uint8_t* buf = malloc(BCE_CHAR_VALUE_MAX);
    if(buf) {
        for(size_t i = 0; i < hc; i++) {
            uint8_t len = 0;
            if(ble_central_read(handles[i], buf, BCE_CHAR_VALUE_MAX, &len, BCE_OP_TIMEOUT_MS)) {
                furi_mutex_acquire(e->device_mutex, FuriWaitForever);
                BceCharacteristic* c = find_char(e, handles[i], NULL);
                if(c) bce_char_set_value(c, buf, len);
                furi_mutex_release(e->device_mutex);
            }
        }
        free(buf);
    }
    bce_fire(e, BceEvtVulnReadDone);
}

static void do_vuln_probe(BceEngine* e) {
    e->vuln_confirmed_count = 0;
    /* iterate the (worker-owned, stable) tree; round-trip the cached bytes */
    uint8_t* buf = malloc(BCE_CHAR_VALUE_MAX); /* keep worker stack frame tiny */
    if(e->device && buf) {
        for(size_t si = 0; si < bce_device_service_count(e->device); si++) {
            BceService* s = bce_device_service_at(e->device, si);
            for(size_t ci = 0; ci < bce_service_char_count(s); ci++) {
                BceCharacteristic* c = bce_service_char_at(s, ci);
                uint8_t props = bce_char_props(c);
                if(!(props & 0x0C)) continue; /* not writable */
                uint8_t len = 0;
                furi_mutex_acquire(e->device_mutex, FuriWaitForever);
                const uint8_t* v = bce_char_value(c, &len);
                if(len > 0) memcpy(buf, v, len);
                uint16_t h = bce_char_value_handle(c);
                furi_mutex_release(e->device_mutex);
                if(len == 0) continue; /* nothing safe to round-trip */
                bool wr = (props & 0x08) != 0;
                if(ble_central_write(h, buf, len, wr, BCE_OP_TIMEOUT_MS)) {
                    if(e->vuln_confirmed_count < 32)
                        e->vuln_confirmed[e->vuln_confirmed_count++] = h;
                }
            }
        }
    }
    if(buf) free(buf);
    bce_fire(e, BceEvtVulnProbeDone);
}

static void scan_start_now(BceEngine* e) {
    if(e->scanning) return;
    /* is_advertising isn't exported to faps, so stop unconditionally and restore
     * advertising at free (Flipper's resting state). */
    furi_hal_bt_stop_advertising();
    e->advertising_stopped = true;
    if(ble_central_scan_start(scan_cb, e)) e->scanning = true;
}

static void scan_stop_now(BceEngine* e) {
    if(!e->scanning) return;
    ble_central_scan_stop();
    e->scanning = false;
}

static int32_t bce_worker(void* ctx) {
    BceEngine* e = ctx;
    BceCmd cmd;
    while(furi_message_queue_get(e->cmd_queue, &cmd, FuriWaitForever) == FuriStatusOk) {
        switch(cmd.type) {
        case CmdStop:
            return 0;
        case CmdConnect:
            do_connect(e, cmd.addr, cmd.addr_type);
            break;
        case CmdDisconnect:
            do_disconnect(e);
            break;
        case CmdRead:
            do_read(e, cmd.handle);
            break;
        case CmdWrite:
            do_write(e, cmd.handle, cmd.data, cmd.len, cmd.with_response);
            break;
        case CmdSubscribe:
            do_sub(e, cmd.handle, true);
            break;
        case CmdUnsubscribe:
            do_sub(e, cmd.handle, false);
            break;
        case CmdScanStart:
            scan_start_now(e);
            break;
        case CmdScanStop:
            scan_stop_now(e);
            break;
        case CmdVulnReadAll:
            do_vuln_read_all(e);
            break;
        case CmdVulnProbe:
            do_vuln_probe(e);
            break;
        }
    }
    return 0;
}

static void post(BceEngine* e, const BceCmd* cmd) {
    furi_message_queue_put(e->cmd_queue, cmd, FuriWaitForever);
}

/* ---- public API ---- */

bool bce_engine_stack_ok(void) {
    return furi_hal_bt_is_central_supported();
}

BceEngine* bce_engine_alloc(void) {
    BceEngine* e = malloc(sizeof(BceEngine));
    memset(e, 0, sizeof(BceEngine));
    e->scan_mutex = furi_mutex_alloc(FuriMutexTypeNormal);
    e->device_mutex = furi_mutex_alloc(FuriMutexTypeNormal);
    e->notify_mutex = furi_mutex_alloc(FuriMutexTypeNormal);
    e->cmd_queue = furi_message_queue_alloc(8, sizeof(BceCmd));

    ble_central_init();
    ble_central_set_notify_callback(notify_cb, e);

    /* 4096: the ble_central_read/write/enumerate calls descend deep into the
     * stack's ACI/HCI layer; the vuln sweep drives them in a tight loop. Value
     * buffers are heap-allocated to keep worker frames small. */
    e->worker = furi_thread_alloc_ex("BceWorker", 4096, bce_worker, e);
    furi_thread_start(e->worker);
    return e;
}

void bce_engine_free(BceEngine* e) {
    if(!e) return;
    bce_engine_scan_stop(e);
    if(e->connected) {
        BceCmd c = {.type = CmdDisconnect};
        post(e, &c);
    }
    BceCmd stop = {.type = CmdStop};
    post(e, &stop);
    furi_thread_join(e->worker);
    furi_thread_free(e->worker);

    ble_central_set_notify_callback(NULL, NULL);
    for(int i = 0; i < 5 && !ble_central_deinit(); i++) furi_delay_ms(50);
    if(e->advertising_stopped) furi_hal_bt_start_advertising();

    if(e->device) bce_device_free(e->device);
    furi_message_queue_free(e->cmd_queue);
    furi_mutex_free(e->scan_mutex);
    furi_mutex_free(e->device_mutex);
    furi_mutex_free(e->notify_mutex);
    free(e);
}

void bce_engine_set_event_cb(BceEngine* e, BceEngineEventCb cb, void* ctx) {
    e->event_cb = cb;
    e->event_ctx = ctx;
}

uint8_t bce_engine_last_status(BceEngine* e) {
    return e->last_status;
}

void bce_engine_scan_start(BceEngine* e) {
    /* Serialized on the worker so a scan never overlaps an in-flight
     * connect/enumerate (controller allows one GAP procedure at a time). */
    BceCmd c = {.type = CmdScanStart};
    post(e, &c);
}

void bce_engine_scan_stop(BceEngine* e) {
    BceCmd c = {.type = CmdScanStop};
    post(e, &c);
}

size_t bce_engine_scan_count(BceEngine* e) {
    furi_mutex_acquire(e->scan_mutex, FuriWaitForever);
    size_t n = e->scan_count;
    furi_mutex_release(e->scan_mutex);
    return n;
}

bool bce_engine_scan_at(BceEngine* e, size_t i, BceScanEntry* out) {
    bool ok = false;
    furi_mutex_acquire(e->scan_mutex, FuriWaitForever);
    if(i < e->scan_count) {
        *out = e->scan[i];
        ok = true;
    }
    furi_mutex_release(e->scan_mutex);
    return ok;
}

void bce_engine_scan_clear(BceEngine* e) {
    furi_mutex_acquire(e->scan_mutex, FuriWaitForever);
    e->scan_count = 0;
    furi_mutex_release(e->scan_mutex);
}

void bce_engine_connect(BceEngine* e, const uint8_t addr[6], uint8_t addr_type) {
    BceCmd c = {.type = CmdConnect, .addr_type = addr_type};
    memcpy(c.addr, addr, 6);
    post(e, &c);
}

void bce_engine_disconnect(BceEngine* e) {
    BceCmd c = {.type = CmdDisconnect};
    post(e, &c);
}

bool bce_engine_is_connected(BceEngine* e) {
    return e->connected;
}

const BceDevice* bce_engine_device(BceEngine* e) {
    return e->device;
}

void bce_engine_read(BceEngine* e, uint16_t value_handle) {
    BceCmd c = {.type = CmdRead, .handle = value_handle};
    post(e, &c);
}

void bce_engine_write(
    BceEngine* e,
    uint16_t value_handle,
    const uint8_t* data,
    uint8_t len,
    bool with_response) {
    BceCmd c = {.type = CmdWrite, .handle = value_handle, .with_response = with_response};
    if(len > BCE_CHAR_VALUE_MAX) len = BCE_CHAR_VALUE_MAX;
    c.len = len;
    memcpy(c.data, data, len);
    post(e, &c);
}

void bce_engine_subscribe(BceEngine* e, uint16_t value_handle) {
    BceCmd c = {.type = CmdSubscribe, .handle = value_handle};
    post(e, &c);
}

void bce_engine_unsubscribe(BceEngine* e, uint16_t value_handle) {
    BceCmd c = {.type = CmdUnsubscribe, .handle = value_handle};
    post(e, &c);
}

void bce_engine_vuln_read_all(BceEngine* e) {
    BceCmd c = {.type = CmdVulnReadAll};
    post(e, &c);
}

void bce_engine_vuln_probe(BceEngine* e) {
    BceCmd c = {.type = CmdVulnProbe};
    post(e, &c);
}

size_t bce_engine_vuln_confirmed_count(BceEngine* e) {
    size_t n;
    furi_mutex_acquire(e->device_mutex, FuriWaitForever);
    n = e->vuln_confirmed_count;
    furi_mutex_release(e->device_mutex);
    return n;
}

bool bce_engine_vuln_confirmed(BceEngine* e, size_t i, uint16_t* handle) {
    bool ok = false;
    furi_mutex_acquire(e->device_mutex, FuriWaitForever);
    if(i < e->vuln_confirmed_count) {
        *handle = e->vuln_confirmed[i];
        ok = true;
    }
    furi_mutex_release(e->device_mutex);
    return ok;
}

size_t bce_engine_notify_count(BceEngine* e) {
    furi_mutex_acquire(e->notify_mutex, FuriWaitForever);
    size_t n = e->notify_count;
    furi_mutex_release(e->notify_mutex);
    return n;
}

bool bce_engine_notify_at(BceEngine* e, size_t i, BceNotifyEntry* out) {
    bool ok = false;
    furi_mutex_acquire(e->notify_mutex, FuriWaitForever);
    if(i < e->notify_count) {
        *out = e->notify[i];
        ok = true;
    }
    furi_mutex_release(e->notify_mutex);
    return ok;
}

void bce_engine_notify_clear(BceEngine* e) {
    furi_mutex_acquire(e->notify_mutex, FuriWaitForever);
    e->notify_count = 0;
    furi_mutex_release(e->notify_mutex);
}
