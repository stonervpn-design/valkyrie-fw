#include "chameleon_ble.h"
#include <furi/furi.h>
#include <furi_ble/central.h>
#include <string.h>

#define CHAMELEON_BLE_BUF_MAX 512u
#define CHAMELEON_BLE_TX_CHUNK 20u // (minimum ATT_MTU 23) - 3: the largest WoR payload any link accepts
#define TAG                    "ChameleonBle"

// Nordic UART Service, 128-bit UUIDs in little-endian (controller) order.
// Service 6E400001-..., RX(write) ...0002..., TX(notify) ...0003...; they
// differ only in byte index 12.
static const uint8_t nus_service[16] =
    {0x9E, 0xCA, 0xDC, 0x24, 0x0E, 0xE5, 0xA9, 0xE0, 0x93, 0xF3, 0xA3, 0xB5, 0x01, 0x00, 0x40, 0x6E};
static const uint8_t nus_rx[16] =
    {0x9E, 0xCA, 0xDC, 0x24, 0x0E, 0xE5, 0xA9, 0xE0, 0x93, 0xF3, 0xA3, 0xB5, 0x02, 0x00, 0x40, 0x6E};
static const uint8_t nus_tx[16] =
    {0x9E, 0xCA, 0xDC, 0x24, 0x0E, 0xE5, 0xA9, 0xE0, 0x93, 0xF3, 0xA3, 0xB5, 0x03, 0x00, 0x40, 0x6E};

struct ChameleonBle {
    uint16_t rx_handle; // NUS RX value handle (we write here)
    uint16_t tx_handle; // NUS TX value handle (notifications arrive here)
    uint16_t tx_cccd; // NUS TX CCCD handle
    bool connected;
    FuriMutex* lock;
    FuriSemaphore* resp_sem;
    uint8_t buf[CHAMELEON_BLE_BUF_MAX];
    size_t buf_len;
    bool frame_ready;
};

// BLE event thread: keep it short, buffer bytes, signal when a full frame is in.
static void chameleon_notify_cb(uint16_t handle, const uint8_t* data, uint16_t len, void* context) {
    ChameleonBle* c = context;
    if(!c || handle != c->tx_handle) return;

    bool ready = false;
    furi_mutex_acquire(c->lock, FuriWaitForever);
    // A legitimate response frame (<= ~490 B) always fits; overflowing the
    // buffer means the accumulation has desynchronised (stale/garbage bytes),
    // so drop what we have and resync from this notification rather than
    // wedging every subsequent decode until the next exchange resets state.
    if(c->buf_len + len > CHAMELEON_BLE_BUF_MAX) {
        c->buf_len = 0;
    }
    if(c->buf_len + len <= CHAMELEON_BLE_BUF_MAX) {
        memcpy(c->buf + c->buf_len, data, len);
        c->buf_len += len;
    }
    uint16_t cmd, status, dlen;
    const uint8_t* d;
    if(chameleon_frame_decode(c->buf, c->buf_len, &cmd, &status, &d, &dlen)) {
        c->frame_ready = true;
        ready = true;
    }
    furi_mutex_release(c->lock);

    if(ready) furi_semaphore_release(c->resp_sem);
}

ChameleonBle* chameleon_ble_alloc(void) {
    ChameleonBle* c = malloc(sizeof(ChameleonBle));
    memset(c, 0, sizeof(ChameleonBle));
    c->lock = furi_mutex_alloc(FuriMutexTypeNormal);
    c->resp_sem = furi_semaphore_alloc(1, 0);
    return c;
}

void chameleon_ble_free(ChameleonBle* c) {
    if(!c) return;
    chameleon_ble_disconnect(c);
    furi_semaphore_free(c->resp_sem);
    furi_mutex_free(c->lock);
    free(c);
}

bool chameleon_ble_connect(
    ChameleonBle* c,
    const uint8_t addr[6],
    uint8_t addr_type,
    uint32_t timeout_ms) {
    if(!c) return false;
    if(!ble_central_connect(addr, addr_type, timeout_ms)) {
        FURI_LOG_W(TAG, "connect failed");
        return false;
    }
    ble_central_exchange_mtu(timeout_ms); // best effort; small frames fit either way

    uint16_t rx_val = 0, rx_cccd = 0, tx_val = 0, tx_cccd = 0;
    if(!ble_central_find_characteristic_128(nus_service, nus_rx, &rx_val, &rx_cccd, timeout_ms) ||
       !ble_central_find_characteristic_128(nus_service, nus_tx, &tx_val, &tx_cccd, timeout_ms)) {
        FURI_LOG_W(TAG, "NUS characteristics not found");
        ble_central_disconnect();
        return false;
    }

    c->rx_handle = rx_val;
    c->tx_handle = tx_val;
    c->tx_cccd = tx_cccd;
    c->buf_len = 0;
    c->frame_ready = false;

    ble_central_set_notify_callback(chameleon_notify_cb, c);
    if(tx_cccd) ble_central_subscribe(tx_cccd, timeout_ms);
    c->connected = true;
    return true;
}

void chameleon_ble_disconnect(ChameleonBle* c) {
    if(!c || !c->connected) return;
    ble_central_set_notify_callback(NULL, NULL);
    ble_central_disconnect();
    c->connected = false;
}

bool chameleon_ble_is_connected(const ChameleonBle* c) {
    return c && c->connected && ble_central_is_connected();
}

bool chameleon_ble_exchange(
    ChameleonBle* c,
    uint16_t cmd,
    const uint8_t* req,
    uint16_t req_len,
    uint16_t* out_status,
    uint8_t* resp,
    uint16_t resp_cap,
    uint16_t* resp_len,
    uint32_t timeout_ms) {
    if(!c || !c->connected) return false;

    uint8_t frame[CHAMELEON_BLE_BUF_MAX];
    size_t flen = chameleon_frame_encode(cmd, req, req_len, frame, sizeof(frame));
    if(!flen) return false;

    // Reset reassembly state and drain any stale completion token together
    // under the lock: the notify callback also takes c->lock, so holding it
    // here stops a late notification from refilling the buffer or re-posting
    // the semaphore in the window between the drain and the reset.
    furi_mutex_acquire(c->lock, FuriWaitForever);
    while(furi_semaphore_acquire(c->resp_sem, 0) == FuriStatusOk) {
    }
    c->buf_len = 0;
    c->frame_ready = false;
    furi_mutex_release(c->lock);

    // Send the frame in small chunks. A Write-Without-Response longer than
    // (ATT_MTU - 3) is rejected by the controller, and the MTU may never have
    // been raised past the 23-byte BLE minimum, so a single unchunked write
    // silently drops every data-carrying command (key-check, set-emu-id,
    // block-write, anti-coll push) while tiny status reads still squeak
    // through. 20 bytes = (minimum ATT_MTU 23) - 3, which every link supports,
    // so it is always accepted; the CU reassembles the NUS byte stream, so a
    // command may span several writes.
    for(size_t off = 0; off < flen;) {
        uint16_t n = (flen - off > CHAMELEON_BLE_TX_CHUNK) ? CHAMELEON_BLE_TX_CHUNK :
                                                             (uint16_t)(flen - off);
        bool w = false;
        for(int attempt = 0; attempt < 5 && !w; attempt++) {
            w = ble_central_write(c->rx_handle, frame + off, (uint8_t)n, false, timeout_ms);
            if(!w) furi_delay_ms(5); // controller TX queue full; let it drain
        }
        if(!w) {
            FURI_LOG_W(TAG, "write cmd %u chunk@%u failed", cmd, (unsigned)off);
            return false;
        }
        off += n;
    }

    if(furi_semaphore_acquire(c->resp_sem, timeout_ms) != FuriStatusOk) {
        FURI_LOG_W(TAG, "timeout waiting for resp to cmd %u", cmd);
        return false;
    }

    bool ok = false;
    furi_mutex_acquire(c->lock, FuriWaitForever);
    uint16_t rcmd = 0, rstatus = 0, rdlen = 0;
    const uint8_t* d = NULL;
    if(chameleon_frame_decode(c->buf, c->buf_len, &rcmd, &rstatus, &d, &rdlen) && rcmd == cmd) {
        if(out_status) *out_status = rstatus;
        if(resp_len) *resp_len = rdlen;
        if(resp && resp_cap) {
            uint16_t n = rdlen < resp_cap ? rdlen : resp_cap;
            if(d && n) memcpy(resp, d, n);
        }
        ok = true;
        FURI_LOG_I(TAG, "cmd %u -> status 0x%04X len %u", cmd, rstatus, rdlen);
    } else {
        FURI_LOG_W(TAG, "cmd %u: bad/mismatched reply (rcmd %u buf_len %u)", cmd, rcmd, c->buf_len);
    }
    furi_mutex_release(c->lock);
    return ok;
}
