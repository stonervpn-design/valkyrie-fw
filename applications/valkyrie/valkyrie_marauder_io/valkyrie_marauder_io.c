// Valkyrie Marauder IO — resident relay daemon.
//
// Launched ONCE over RPC by the Valkyrie companion (MarauderBleLink.kt). It opens the Flipper's GPIO
// UART (pin 13 = TX -> board RX, pin 14 = RX <- board TX, 115200 8N1 — where the BFFB v2 / ESP32
// Marauder is wired) and then stays resident, servicing commands through files so the app never has
// to launch a FAP per command (which jammed the loader/RPC after many launches):
//
//   /ext/apps_data/valkyrie_companion/mar_cmd.txt   app writes "<command>\n<captureMs>\n"
//   /ext/apps_data/valkyrie_companion/mar_out.txt   daemon writes the board's reply here
//   /ext/apps_data/valkyrie_companion/mar_stop      app touches this to make the daemon exit
//
// Protocol: daemon polls for mar_cmd.txt; on seeing it, deletes it, flushes stale RX, sends the
// command, collects the reply for captureMs, writes mar_out.txt. Exits on mar_stop or after an idle
// timeout (so it doesn't hold the UART forever). UART handling mirrors bffb-deauth's bffb_uart.c.

#include <furi.h>
#include <furi_hal.h>
#include <furi_hal_serial.h>
#include <furi_hal_serial_control.h>
#include <expansion/expansion.h>
#include <storage/storage.h>
#include <stdlib.h>
#include <string.h>

#define TAG "ValkyrieMarauderIO"
#define VALKYRIE_DIR  EXT_PATH("apps_data/valkyrie_companion")
#define VALKYRIE_CMD  EXT_PATH("apps_data/valkyrie_companion/mar_cmd.txt")
#define VALKYRIE_OUT  EXT_PATH("apps_data/valkyrie_companion/mar_out.txt")
#define VALKYRIE_STOP EXT_PATH("apps_data/valkyrie_companion/mar_stop")
#define UART_BAUD 115200u
#define RX_STREAM_SZ 8192
#define OUT_CAP 60000u
#define IDLE_MS 120000u // exit after 2 min with no command → frees the UART for other apps

typedef struct {
    FuriStreamBuffer* rx;
} RelayCtx;

static void valkyrie_mar_on_irq(FuriHalSerialHandle* h, FuriHalSerialRxEvent ev, void* ctx) {
    RelayCtx* c = ctx;
    if(ev & FuriHalSerialRxEventData) {
        // Drain the whole FIFO: one read per IRQ drops bytes on bursty ESP output.
        while(furi_hal_serial_async_rx_available(h)) {
            uint8_t b = furi_hal_serial_async_rx(h);
            furi_stream_buffer_send(c->rx, &b, 1, 0);
        }
    }
}

// Read + parse mar_cmd.txt (line 1 = command, line 2 = captureMs). Returns false if not present.
static bool valkyrie_read_cmd(Storage* s, char* cmd, size_t cmdsz, uint32_t* capture_ms) {
    File* f = storage_file_alloc(s);
    bool ok = false;
    if(storage_file_open(f, VALKYRIE_CMD, FSAM_READ, FSOM_OPEN_EXISTING)) {
        char buf[320];
        uint16_t rd = storage_file_read(f, buf, sizeof(buf) - 1);
        buf[rd] = '\0';
        const char* nl = strchr(buf, '\n');
        size_t len = nl ? (size_t)(nl - buf) : strlen(buf);
        if(len >= cmdsz) len = cmdsz - 1;
        memcpy(cmd, buf, len);
        cmd[len] = '\0';
        *capture_ms = 1500;
        if(nl) {
            int ms = atoi(nl + 1);
            if(ms >= 100 && ms <= 30000) *capture_ms = (uint32_t)ms;
        }
        ok = true;
    }
    storage_file_close(f);
    storage_file_free(f);
    return ok;
}

static void valkyrie_write_out(Storage* s, FuriString* out) {
    File* f = storage_file_alloc(s);
    if(storage_file_open(f, VALKYRIE_OUT, FSAM_WRITE, FSOM_CREATE_ALWAYS)) {
        size_t len = furi_string_size(out);
        if(len == 0) {
            const char* m = "[relay] (no reply from board)\n";
            storage_file_write(f, m, strlen(m));
        } else {
            const char* d = furi_string_get_cstr(out);
            size_t off = 0;
            while(off < len) {
                size_t c = len - off;
                if(c > 512) c = 512;
                if(storage_file_write(f, d + off, c) != c) break;
                off += c;
            }
        }
    }
    storage_file_close(f);
    storage_file_free(f);
}

int32_t valkyrie_marauder_io_app(void* p) {
    UNUSED(p);

    RelayCtx ctx;
    ctx.rx = furi_stream_buffer_alloc(RX_STREAM_SZ, 1);

    // The Expansion service owns GPIO 13/14 by default; disable it before acquiring the
    // USART (acquire returns NULL / the HAL furi_check-crashes otherwise), and move the
    // log/console off USART1 so FURI_LOG does not collide with pin 13. Restored on exit.
    Expansion* expansion = furi_record_open(RECORD_EXPANSION);
    expansion_disable(expansion);
    furi_hal_serial_control_set_logging_config(FuriHalSerialIdLpuart, 230400);

    FuriHalSerialHandle* serial = furi_hal_serial_control_acquire(FuriHalSerialIdUsart);
    Storage* storage = furi_record_open(RECORD_STORAGE);
    storage_common_mkdir(storage, VALKYRIE_DIR);

    if(!serial) {
        FuriString* e = furi_string_alloc_set_str("[relay] UART busy (another app holds it)\n");
        valkyrie_write_out(storage, e);
        furi_string_free(e);
        furi_record_close(RECORD_STORAGE);
        furi_stream_buffer_free(ctx.rx);
        furi_hal_serial_control_set_logging_config(FuriHalSerialIdUsart, 230400);
        expansion_enable(expansion);
        furi_record_close(RECORD_EXPANSION);
        return -2;
    }
    furi_hal_serial_init(serial, UART_BAUD);
    furi_hal_serial_async_rx_start(serial, valkyrie_mar_on_irq, &ctx, false);

    // clear any stale control files from a previous run
    storage_simply_remove(storage, VALKYRIE_STOP);

    uint32_t last = furi_get_tick();
    const uint32_t idle_ticks = furi_ms_to_ticks(IDLE_MS);
    char cmd[256];
    uint32_t capture_ms;
    uint8_t buf[128];

    while(true) {
        if(storage_file_exists(storage, VALKYRIE_STOP)) {
            storage_simply_remove(storage, VALKYRIE_STOP);
            // politely stop any running board scan/attack before releasing the UART
            const char* st = "stopscan\n";
            furi_hal_serial_tx(serial, (const uint8_t*)st, strlen(st));
            furi_hal_serial_tx_wait_complete(serial);
            break;
        }
        if(valkyrie_read_cmd(storage, cmd, sizeof(cmd), &capture_ms)) {
            storage_simply_remove(storage, VALKYRIE_CMD);
            // flush any stale RX before this command
            while(furi_stream_buffer_receive(ctx.rx, buf, sizeof(buf), 0) > 0) {}
            if(cmd[0] != '\0') {
                furi_hal_serial_tx(serial, (const uint8_t*)cmd, strlen(cmd));
                furi_hal_serial_tx(serial, (const uint8_t*)"\n", 1);
                furi_hal_serial_tx_wait_complete(serial);
            }
            FuriString* out = furi_string_alloc();
            // wraparound-safe elapsed check (subtraction), matching the idle-timeout below
            const uint32_t cap_start = furi_get_tick();
            const uint32_t cap_dur = furi_ms_to_ticks(capture_ms);
            while((uint32_t)(furi_get_tick() - cap_start) < cap_dur) {
                size_t n = furi_stream_buffer_receive(ctx.rx, buf, sizeof(buf), furi_ms_to_ticks(40));
                for(size_t i = 0; i < n; i++) furi_string_push_back(out, (char)buf[i]);
                if(furi_string_size(out) >= OUT_CAP) break;
            }
            valkyrie_write_out(storage, out);
            furi_string_free(out);
            last = furi_get_tick();
        } else {
            if(furi_get_tick() - last > idle_ticks) break;
            furi_delay_ms(80);
        }
    }

    furi_hal_serial_async_rx_stop(serial);
    furi_hal_serial_deinit(serial);
    furi_hal_serial_control_release(serial);
    furi_hal_serial_control_set_logging_config(FuriHalSerialIdUsart, 230400);
    expansion_enable(expansion);
    furi_record_close(RECORD_EXPANSION);
    furi_record_close(RECORD_STORAGE);
    furi_stream_buffer_free(ctx.rx);
    return 0;
}
