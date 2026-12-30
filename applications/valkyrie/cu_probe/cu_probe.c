/* Stage-2 spike: prove Flipper (BLE central, Full stack) can scan, connect to
 * the Chameleon Ultra over Nordic UART Service, and read its app version.
 * Throwaway. Writes a transcript to /ext/cu_probe.log and shows a dialog. */
#include <furi.h>
#include <furi_hal_bt.h>
#include <furi_ble/central.h>
#include <storage/storage.h>
#include <dialogs/dialogs.h>
#include <stdarg.h>

#define TAG      "CuProbe"
#define LOG_PATH "/ext/cu_probe.log"

/* Nordic UART Service, 128-bit UUIDs in little-endian byte order (ST ACI order).
 * 6E400001-B5A3-F393-E0A9-E50E24DCCA9E (svc), ...0002 (RX write), ...0003 (TX notify) */
static const uint8_t NUS_SVC[16] = {
    0x9E, 0xCA, 0xDC, 0x24, 0x0E, 0xE5, 0xA9, 0xE0,
    0x93, 0xF3, 0xA3, 0xB5, 0x01, 0x00, 0x40, 0x6E};
static const uint8_t NUS_RX[16] = {
    0x9E, 0xCA, 0xDC, 0x24, 0x0E, 0xE5, 0xA9, 0xE0,
    0x93, 0xF3, 0xA3, 0xB5, 0x02, 0x00, 0x40, 0x6E};
static const uint8_t NUS_TX[16] = {
    0x9E, 0xCA, 0xDC, 0x24, 0x0E, 0xE5, 0xA9, 0xE0,
    0x93, 0xF3, 0xA3, 0xB5, 0x03, 0x00, 0x40, 0x6E};

typedef struct {
    FuriString* log;
    FuriMutex* lock;
    FuriSemaphore* notify_sem;
    uint8_t found;
    uint8_t addr[6];
    uint8_t addr_type;
    int8_t rssi;
    uint8_t notify_buf[64];
    uint16_t notify_len;
} CuProbe;

static void cu_log(CuProbe* p, const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    char line[160];
    vsnprintf(line, sizeof(line), fmt, args);
    va_end(args);
    FURI_LOG_I(TAG, "%s", line);
    furi_string_cat_printf(p->log, "%s\n", line);
}

static bool contains_chameleon(const char* n, uint8_t len) {
    /* case-insensitive search for "hamele" */
    if(len < 6) return false;
    for(uint8_t i = 0; i + 6 <= len; i++) {
        const char* s = n + i;
        if((s[0] | 0x20) == 'h' && (s[1] | 0x20) == 'a' && (s[2] | 0x20) == 'm' &&
           (s[3] | 0x20) == 'e' && (s[4] | 0x20) == 'l' && (s[5] | 0x20) == 'e')
            return true;
    }
    return false;
}

static void scan_cb(const BleCentralAdvReport* r, void* ctx) {
    CuProbe* p = ctx;
    const uint8_t* nm = NULL;
    uint8_t nl = 0;
    char name[32] = {0};
    if(ble_central_adv_find(r, 0x09, &nm, &nl) || ble_central_adv_find(r, 0x08, &nm, &nl)) {
        if(nl > 31) nl = 31;
        memcpy(name, nm, nl);
    }
    bool has_nus = false;
    const uint8_t* su = NULL;
    uint8_t sl = 0;
    if(ble_central_adv_find(r, 0x07, &su, &sl) || ble_central_adv_find(r, 0x06, &su, &sl)) {
        if(sl >= 16 && memcmp(su, NUS_SVC, 16) == 0) has_nus = true;
    }
    furi_mutex_acquire(p->lock, FuriWaitForever);
    if(!p->found) {
        cu_log(p,
             "adv %02X:%02X:%02X:%02X:%02X:%02X rssi=%d name='%s'%s",
             r->addr[5], r->addr[4], r->addr[3], r->addr[2], r->addr[1], r->addr[0], r->rssi,
             name, has_nus ? " [NUS]" : "");
        if(has_nus || contains_chameleon(name, nl)) {
            memcpy(p->addr, r->addr, 6);
            p->addr_type = r->addr_type;
            p->rssi = r->rssi;
            p->found = 1;
            cu_log(p, ">> selected above as Chameleon");
        }
    }
    furi_mutex_release(p->lock);
}

static void notify_cb(uint16_t handle, const uint8_t* data, uint16_t len, void* ctx) {
    CuProbe* p = ctx;
    UNUSED(handle);
    furi_mutex_acquire(p->lock, FuriWaitForever);
    uint16_t n = len > sizeof(p->notify_buf) ? sizeof(p->notify_buf) : len;
    memcpy(p->notify_buf, data, n);
    p->notify_len = n;
    furi_mutex_release(p->lock);
    furi_semaphore_release(p->notify_sem);
}

static uint8_t lrc(const uint8_t* b, size_t n) {
    uint8_t s = 0;
    for(size_t i = 0; i < n; i++) s = (uint8_t)(s + b[i]);
    return (uint8_t)(0x100 - s);
}

int32_t cu_probe_app(void* arg) {
    UNUSED(arg);
    CuProbe* p = malloc(sizeof(CuProbe));
    memset(p, 0, sizeof(CuProbe));
    p->log = furi_string_alloc();
    p->lock = furi_mutex_alloc(FuriMutexTypeNormal);
    p->notify_sem = furi_semaphore_alloc(1, 0);

    cu_log(p, "CU Probe start");
    if(!furi_hal_bt_is_central_supported()) {
        cu_log(p, "ERROR central NOT supported - not on Full BLE stack");
        goto out;
    }
    cu_log(p, "central supported (Full stack)");

    furi_hal_bt_stop_advertising();
    ble_central_init();

    cu_log(p, "scanning 8s...");
    if(!ble_central_scan_start(scan_cb, p)) {
        cu_log(p, "scan_start FAILED status=0x%02X", ble_central_last_status());
        goto deinit;
    }
    furi_delay_ms(8000);
    ble_central_scan_stop();

    if(!p->found) {
        cu_log(p, "no Chameleon found (is BLE on, device awake?)");
        goto deinit;
    }

    cu_log(p, "connecting...");
    if(!ble_central_connect(p->addr, p->addr_type, 6000)) {
        cu_log(p, "connect FAILED status=0x%02X", ble_central_last_status());
        goto deinit;
    }
    cu_log(p, "connected handle=0x%04X", ble_central_connection_handle());
    ble_central_exchange_mtu(2000);

    uint16_t rx = 0, tx = 0, cccd = 0;
    if(!ble_central_find_characteristic_128(NUS_SVC, NUS_RX, &rx, NULL, 3000)) {
        cu_log(p, "NUS RX not found status=0x%02X", ble_central_last_status());
        goto disc;
    }
    if(!ble_central_find_characteristic_128(NUS_SVC, NUS_TX, &tx, &cccd, 3000)) {
        cu_log(p, "NUS TX not found status=0x%02X", ble_central_last_status());
        goto disc;
    }
    cu_log(p, "NUS rx=0x%04X tx=0x%04X cccd=0x%04X", rx, tx, cccd);

    ble_central_set_notify_callback(notify_cb, p);
    if(cccd) ble_central_subscribe(cccd, 2000);

    /* GET_APP_VERSION = cmd 1000 (0x03E8), no data */
    uint8_t f[10];
    f[0] = 0x11;
    f[2] = 0x03;
    f[3] = 0xE8;
    f[4] = 0x00;
    f[5] = 0x00;
    f[6] = 0x00;
    f[7] = 0x00;
    f[1] = lrc(f, 1);
    f[8] = lrc(f, 8);
    f[9] = lrc(f, 9);
    cu_log(p, "send GET_APP_VERSION");
    if(!ble_central_write(rx, f, 10, false, 3000)) {
        cu_log(p, "write FAILED status=0x%02X", ble_central_last_status());
        goto disc;
    }

    if(furi_semaphore_acquire(p->notify_sem, 3000) == FuriStatusOk) {
        furi_mutex_acquire(p->lock, FuriWaitForever);
        FuriString* hex = furi_string_alloc();
        for(uint16_t i = 0; i < p->notify_len; i++)
            furi_string_cat_printf(hex, "%02X ", p->notify_buf[i]);
        cu_log(p, "resp(%u): %s", p->notify_len, furi_string_get_cstr(hex));
        if(p->notify_len >= 11 && p->notify_buf[0] == 0x11) {
            uint16_t dlen = (uint16_t)((p->notify_buf[6] << 8) | p->notify_buf[7]);
            if(dlen >= 2)
                cu_log(p, "*** Chameleon APP version = %u.%u ***", p->notify_buf[9],
                     p->notify_buf[10]);
        }
        furi_string_free(hex);
        furi_mutex_release(p->lock);
    } else {
        cu_log(p, "no response (timeout)");
    }

disc:
    ble_central_disconnect();
deinit:
    ble_central_deinit();
    furi_hal_bt_start_advertising();
out:;
    Storage* storage = furi_record_open(RECORD_STORAGE);
    File* file = storage_file_alloc(storage);
    if(storage_file_open(file, LOG_PATH, FSAM_WRITE, FSOM_CREATE_ALWAYS)) {
        storage_file_write(file, furi_string_get_cstr(p->log), furi_string_size(p->log));
    }
    storage_file_close(file);
    storage_file_free(file);
    furi_record_close(RECORD_STORAGE);

    DialogsApp* dialogs = furi_record_open(RECORD_DIALOGS);
    DialogMessage* dm = dialog_message_alloc();
    dialog_message_set_header(dm, "CU Probe done", 64, 2, AlignCenter, AlignTop);
    dialog_message_set_text(dm, "Result in\n/ext/cu_probe.log", 64, 32, AlignCenter, AlignCenter);
    dialog_message_set_buttons(dm, NULL, NULL, "OK");
    dialog_message_show(dialogs, dm);
    dialog_message_free(dm);
    furi_record_close(RECORD_DIALOGS);

    furi_semaphore_free(p->notify_sem);
    furi_mutex_free(p->lock);
    furi_string_free(p->log);
    free(p);
    return 0;
}
