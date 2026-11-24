// Valkyrie IO — unified resident daemon: CC1101 (Sub-GHz) + BFFB UART relay, CONCURRENTLY.
//
// The Flipper's loader only runs one FAP at a time, which is why the old split helpers
// (valkyrie_subghz_io + valkyrie_marauder_io) had to take turns. But the STM32WB can drive the
// internal CC1101 (on the internal SPI bus) and the GPIO UART (pins 13 TX / 14 RX, where
// the BFFB v2 / ESP32 Marauder lives) at the same time — different peripherals. This one
// FAP holds both and services two file command channels in a cooperative loop, so the
// companion can sweep sub-GHz WHILE driving the Marauder board, board left on the Flipper.
//
// Command files in /ext/apps_data/valkyrie_companion:
//   io_cmd.txt   one Sub-GHz command, consumed on read:
//                  SWEEP <start> <stop> <step> <dev> <outpath> <passes>   passes 0 = continuous
//                  RX    <freq> <dev> <ms> <outpath> <preset>
//                  TX    <path> <freq> <dev> <preset>
//                  STOPSWEEP
//   io_status.txt  result token of the last RX/TX/one-shot sweep (ok/radio-fail/no-device/bad-args)
//   <SWEEP outpath> per-pass "<freqHz> <rssi>\n" spectrum (rewritten each pass while continuous)
//   mar_cmd.txt    "<command>\n<captureMs>\n"  -> relayed to the board
//   mar_out.txt    board reply for the last mar_cmd
//   mar_stop       touch -> stopscan the board (does NOT exit the daemon)
//   io_stop        touch -> exit the daemon (releases CC1101 + UART)
//
// dev 0=int 1=ext 2=auto; preset 0=AM270 1=AM650 2=FM238 3=FM476 4=Pandora-2FSK.
// NOTE: concurrency is with the INTERNAL CC1101. An external CC1101 module shares the GPIO
// header with the UART, so the two can't be wired at once — the daemon still runs, but you'd
// use internal for the simultaneous case.

#include <furi.h>
#include <furi_hal.h>
#include <furi_hal_serial.h>
#include <furi_hal_serial_control.h>
#include <expansion/expansion.h>
#include <storage/storage.h>
#include <gui/gui.h>
#include <gui/view_port.h>
#include <input/input.h>
#include <subghz/devices/devices.h>
#include <lib/subghz/subghz_worker.h>
#include <lib/subghz/environment.h>
#include <lib/subghz/protocols/raw.h>
#include <lib/subghz/subghz_file_encoder_worker.h>

#include "helpers/radio_device_loader.h"
#include "sub_preset.h"
#include "valkyrie_status.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TAG "ValkyrieIO"

#define VALKYRIE_DIR     EXT_PATH("apps_data/valkyrie_companion")
#define VALKYRIE_IO_CMD  EXT_PATH("apps_data/valkyrie_companion/io_cmd.txt")
#define VALKYRIE_IO_STOP EXT_PATH("apps_data/valkyrie_companion/io_stop")
#define VALKYRIE_MAR_CMD EXT_PATH("apps_data/valkyrie_companion/mar_cmd.txt")
#define VALKYRIE_MAR_OUT EXT_PATH("apps_data/valkyrie_companion/mar_out.txt")
#define VALKYRIE_MAR_STOP EXT_PATH("apps_data/valkyrie_companion/mar_stop")

#define VALKYRIE_RX_TMP_NAME "valkyrie_io_rx"
#define VALKYRIE_RX_TMP_PATH EXT_PATH("subghz/valkyrie_io_rx.sub")

#define UART_BAUD 115200u
#define RX_STREAM_SZ 16384 // bigger than the split FAP: UART buffers while a sweep pass runs
#define OUT_CAP 60000u
#define IDLE_MS 300000u // exit after 5 min with nothing active -> frees CC1101 + UART

// ====================== Sub-GHz side (ported from valkyrie_subghz_io) ======================

static const uint8_t VALKYRIE_PRESET_PANDORA_2FSK[] = {
    0x02, 0x0D, 0x0B, 0x06, 0x08, 0x32, 0x07, 0x04, 0x14, 0x00, 0x13, 0x02, 0x12, 0x04,
    0x11, 0x83, 0x10, 0x67, 0x15, 0x47, 0x18, 0x18, 0x19, 0x16, 0x1D, 0x91, 0x1C, 0x00,
    0x1B, 0x07, 0x20, 0xFB, 0x22, 0x10, 0x21, 0x56, 0x00, 0x00, 0xC0, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00,
};

static FuriHalSubGhzPreset valkyrie_preset_enum(int idx) {
    switch(idx) {
    case 0:
        return FuriHalSubGhzPresetOok270Async;
    case 2:
        return FuriHalSubGhzPreset2FSKDev238Async;
    case 3:
        return FuriHalSubGhzPreset2FSKDev476Async;
    default:
        return FuriHalSubGhzPresetOok650Async;
    }
}

static void valkyrie_load_preset(const SubGhzDevice* device, int idx) {
    if(idx == 4) {
        subghz_devices_load_preset(
            device, FuriHalSubGhzPresetCustom, (uint8_t*)VALKYRIE_PRESET_PANDORA_2FSK);
    } else {
        subghz_devices_load_preset(device, valkyrie_preset_enum(idx), NULL);
    }
}

static const char* valkyrie_preset_name(int idx) {
    switch(idx) {
    case 0:
        return "AM270";
    case 2:
        return "FM238";
    case 3:
        return "FM476";
    default:
        return "AM650";
    }
}

static const SubGhzDevice* valkyrie_device_begin(int dev) {
    const SubGhzDevice* device = NULL;
    if(dev == 1 || dev == 2) {
        device = radio_device_loader_set(NULL, SubGhzRadioDeviceTypeExternalCC1101);
        if(device && radio_device_loader_is_external(device)) {
            return device;
        }
    } else {
        device = radio_device_loader_set(NULL, SubGhzRadioDeviceTypeInternal);
    }
    if(!device) device = subghz_devices_get_by_name(SUBGHZ_DEVICE_CC1101_INT_NAME);
    if(device) subghz_devices_begin(device);
    return device;
}

static void valkyrie_device_end(const SubGhzDevice* device) {
    if(!device) return;
    subghz_devices_idle(device);
    subghz_devices_sleep(device);
    radio_device_loader_end(device);
}

static bool valkyrie_copy_file(const char* src, const char* dst) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    bool ok = false;
    File* in = storage_file_alloc(storage);
    File* out = storage_file_alloc(storage);
    do {
        if(!storage_file_open(in, src, FSAM_READ, FSOM_OPEN_EXISTING)) break;
        if(!storage_file_open(out, dst, FSAM_WRITE, FSOM_CREATE_ALWAYS)) break;
        uint8_t buf[512];
        bool io_ok = true;
        while(true) {
            uint16_t rd = storage_file_read(in, buf, sizeof(buf));
            if(rd == 0) break;
            if(storage_file_write(out, buf, rd) != rd) {
                io_ok = false;
                break;
            }
            if(rd < sizeof(buf)) break;
        }
        ok = io_ok;
    } while(false);
    storage_file_close(in);
    storage_file_close(out);
    storage_file_free(in);
    storage_file_free(out);
    furi_record_close(RECORD_STORAGE);
    return ok;
}

static void valkyrie_write_status(const char* token) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    storage_common_mkdir(storage, VALKYRIE_DIR);
    File* f = storage_file_alloc(storage);
    if(storage_file_open(
           f, EXT_PATH("apps_data/valkyrie_companion/io_status.txt"), FSAM_WRITE, FSOM_CREATE_ALWAYS)) {
        storage_file_write(f, token, (uint16_t)strlen(token));
    }
    storage_file_close(f);
    storage_file_free(f);
    furi_record_close(RECORD_STORAGE);
}

static bool valkyrie_do_rx(
    const SubGhzDevice* device,
    uint32_t freq,
    int preset_idx,
    uint32_t ms,
    const char* outpath) {
    SubGhzEnvironment* env = subghz_environment_alloc();
    void* raw = subghz_protocol_decoder_raw_alloc(env);
    SubGhzWorker* worker = subghz_worker_alloc();
    subghz_worker_set_overrun_callback(
        worker, (SubGhzWorkerOverrunCallback)subghz_protocol_decoder_raw_reset);
    subghz_worker_set_pair_callback(
        worker, (SubGhzWorkerPairCallback)subghz_protocol_decoder_raw_feed);
    subghz_worker_set_context(worker, raw);

    SubGhzRadioPreset preset;
    preset.name = furi_string_alloc_set(valkyrie_preset_name(preset_idx));
    preset.frequency = freq;
    preset.data = NULL;
    preset.data_size = 0;

    subghz_devices_reset(device);
    subghz_devices_idle(device);
    valkyrie_load_preset(device, preset_idx);
    subghz_devices_set_frequency(device, freq);

    bool ok = subghz_protocol_raw_save_to_file_init(
        (SubGhzProtocolDecoderRAW*)raw, VALKYRIE_RX_TMP_NAME, &preset);
    if(ok) {
        subghz_devices_start_async_rx(device, subghz_worker_rx_callback, worker);
        subghz_worker_start(worker);
        uint32_t start = furi_get_tick();
        while((furi_get_tick() - start) < furi_ms_to_ticks(ms)) {
            furi_delay_ms(20);
        }
        subghz_worker_stop(worker);
        subghz_devices_stop_async_rx(device);
        subghz_protocol_raw_save_to_file_stop((SubGhzProtocolDecoderRAW*)raw);
        ok = valkyrie_copy_file(VALKYRIE_RX_TMP_PATH, outpath);
    }
    furi_string_free(preset.name);
    subghz_worker_free(worker);
    subghz_protocol_decoder_raw_free(raw);
    subghz_environment_free(env);
    return ok;
}

static bool valkyrie_read_file_head(const char* path, char* buf, size_t bufsize) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    File* f = storage_file_alloc(storage);
    bool ok = false;
    if(storage_file_open(f, path, FSAM_READ, FSOM_OPEN_EXISTING)) {
        uint16_t rd = storage_file_read(f, buf, (uint16_t)(bufsize - 1));
        buf[rd] = '\0';
        ok = true;
    }
    storage_file_close(f);
    storage_file_free(f);
    furi_record_close(RECORD_STORAGE);
    return ok;
}

static void valkyrie_load_tx_preset(const SubGhzDevice* device, const char* path, int preset_idx) {
    char head[2048];
    ValkyriePreset fp;
    if(valkyrie_read_file_head(path, head, sizeof(head))) {
        valkyrie_sub_preset_parse(head, &fp);
        if(fp.has_custom) {
            subghz_devices_load_preset(device, FuriHalSubGhzPresetCustom, fp.regs);
            return;
        }
        if(fp.std_idx >= 0) {
            valkyrie_load_preset(device, fp.std_idx);
            return;
        }
    }
    valkyrie_load_preset(device, preset_idx);
}

static bool
    valkyrie_do_tx(const SubGhzDevice* device, const char* path, uint32_t freq, int preset_idx) {
    subghz_devices_reset(device);
    subghz_devices_idle(device);
    valkyrie_load_tx_preset(device, path, preset_idx);
    subghz_devices_set_frequency(device, freq);

    SubGhzFileEncoderWorker* enc = subghz_file_encoder_worker_alloc();
    bool ok = subghz_file_encoder_worker_start(enc, path, subghz_devices_get_name(device));
    if(ok) {
        furi_delay_ms(100);
        if(subghz_devices_start_async_tx(
               device, subghz_file_encoder_worker_get_level_duration, enc)) {
            while(!subghz_devices_is_async_complete_tx(device)) {
                furi_delay_ms(20);
            }
            subghz_devices_stop_async_tx(device);
        } else {
            ok = false;
        }
        if(subghz_file_encoder_worker_is_running(enc)) subghz_file_encoder_worker_stop(enc);
    }
    subghz_file_encoder_worker_free(enc);
    subghz_devices_idle(device);
    return ok;
}

static float valkyrie_rssi_maxhold(const SubGhzDevice* device) {
    furi_delay_ms(3);
    float best = -127.0f;
    for(int i = 0; i < 4; i++) {
        float r = subghz_devices_get_rssi(device);
        if(r > best) best = r;
        if(i < 3) furi_delay_ms(1);
    }
    return best;
}

// One sweep pass over [start,stop] -> rewrite outpath with "<freqHz> <rssi>\n" lines.
static bool valkyrie_sweep_pass(
    Storage* storage,
    const SubGhzDevice* device,
    uint32_t start,
    uint32_t stop,
    uint32_t step,
    const char* outpath) {
    if(step == 0 || stop < start) return false;
    File* f = storage_file_alloc(storage);
    bool ok = storage_file_open(f, outpath, FSAM_WRITE, FSOM_CREATE_ALWAYS);
    if(ok) {
        char line[48];
        for(uint32_t fq = start; fq <= stop; fq += step) {
            subghz_devices_idle(device);
            subghz_devices_set_frequency(device, fq);
            subghz_devices_set_rx(device);
            float rssi = valkyrie_rssi_maxhold(device);
            int n = snprintf(line, sizeof(line), "%lu %d\n", (unsigned long)fq, (int)rssi);
            if(n > 0) storage_file_write(f, line, (uint16_t)n);
        }
        subghz_devices_idle(device);
    }
    storage_file_close(f);
    storage_file_free(f);
    return ok;
}

// ====================== UART / Marauder relay side (ported from valkyrie_marauder_io) ======================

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

static bool valkyrie_read_mar_cmd(Storage* s, char* cmd, size_t cmdsz, uint32_t* capture_ms) {
    File* f = storage_file_alloc(s);
    bool ok = false;
    if(storage_file_open(f, VALKYRIE_MAR_CMD, FSAM_READ, FSOM_OPEN_EXISTING)) {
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

static void valkyrie_write_mar_out(Storage* s, FuriString* out) {
    File* f = storage_file_alloc(s);
    if(storage_file_open(f, VALKYRIE_MAR_OUT, FSAM_WRITE, FSOM_CREATE_ALWAYS)) {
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

// ====================== one-line Sub-GHz command parse ======================

typedef struct {
    bool active;
    uint32_t start, stop, step;
    char outpath[256];
    const SubGhzDevice* device;
} SweepState;

// Read + consume io_cmd.txt. Returns a malloc-free static-ish copy via out-params; caller acts.
static bool valkyrie_read_io_cmd(Storage* s, char* line, size_t linesz) {
    File* f = storage_file_alloc(s);
    bool ok = false;
    if(storage_file_open(f, VALKYRIE_IO_CMD, FSAM_READ, FSOM_OPEN_EXISTING)) {
        uint16_t rd = storage_file_read(f, line, (uint16_t)(linesz - 1));
        line[rd] = '\0';
        ok = true;
    }
    storage_file_close(f);
    storage_file_free(f);
    return ok;
}

// Stop and release a running continuous sweep.
static void valkyrie_sweep_stop(SweepState* sw) {
    if(sw->active) {
        if(sw->device) valkyrie_device_end(sw->device);
        sw->device = NULL;
        sw->active = false;
    }
}

// Act on one io_cmd line. May (re)start a continuous sweep, run a one-shot RX/TX/SWEEP inline
// (UART IRQ keeps buffering the board during these), or stop a sweep.
static void valkyrie_handle_io_cmd(Storage* storage, SweepState* sw, const char* line) {
    char mode[12] = {0};
    if(sscanf(line, "%11s", mode) != 1) {
        valkyrie_write_status("bad-args");
        return;
    }
    if(strcmp(mode, "STOPSWEEP") == 0) {
        valkyrie_sweep_stop(sw);
        return;
    }
    if(strcmp(mode, "SWEEP") == 0) {
        unsigned long start = 0, stop = 0, step = 0;
        int dev = 0, passes = 0;
        char outpath[256] = {0};
        int n = sscanf(
            line, "%*s %lu %lu %lu %d %255s %d", &start, &stop, &step, &dev, outpath, &passes);
        if(n < 5) {
            valkyrie_write_status("bad-args");
            return;
        }
        if(n < 6) passes = 0;
        valkyrie_sweep_stop(sw); // replace any running sweep
        const SubGhzDevice* device = valkyrie_device_begin(dev);
        if(!device) {
            valkyrie_write_status("no-device");
            return;
        }
        if(passes == 1) {
            // one-shot: a single pass inline, then release the radio
            subghz_devices_reset(device);
            subghz_devices_idle(device);
            subghz_devices_load_preset(device, FuriHalSubGhzPresetOok650Async, NULL);
            bool ok = valkyrie_sweep_pass(storage, device, start, stop, step, outpath);
            valkyrie_device_end(device);
            valkyrie_write_status(ok ? "ok" : "radio-fail");
            return;
        }
        // continuous: keep the radio, sweep one pass per main-loop iteration
        subghz_devices_reset(device);
        subghz_devices_idle(device);
        subghz_devices_load_preset(device, FuriHalSubGhzPresetOok650Async, NULL);
        sw->device = device;
        sw->start = start;
        sw->stop = stop;
        sw->step = step;
        strncpy(sw->outpath, outpath, sizeof(sw->outpath) - 1);
        sw->outpath[sizeof(sw->outpath) - 1] = '\0';
        sw->active = true;
        return;
    }
    if(strcmp(mode, "RX") == 0) {
        unsigned long freq = 0, ms = 0;
        int dev = 0, preset = 1;
        char outpath[256] = {0};
        int n = sscanf(line, "%*s %lu %d %lu %255s %d", &freq, &dev, &ms, outpath, &preset);
        if(n < 4) {
            valkyrie_write_status("bad-args");
            return;
        }
        if(ms == 0) ms = 4000;
        valkyrie_sweep_stop(sw);
        const SubGhzDevice* device = valkyrie_device_begin(dev);
        if(!device) {
            valkyrie_write_status("no-device");
            return;
        }
        bool ok = valkyrie_do_rx(device, (uint32_t)freq, preset, (uint32_t)ms, outpath);
        valkyrie_device_end(device);
        valkyrie_write_status(ok ? "ok" : "radio-fail");
        return;
    }
    if(strcmp(mode, "TX") == 0) {
        unsigned long freq = 0;
        int dev = 0, preset = 1;
        char path[256] = {0};
        int n = sscanf(line, "%*s %255s %lu %d %d", path, &freq, &dev, &preset);
        if(n < 3) {
            valkyrie_write_status("bad-args");
            return;
        }
        valkyrie_sweep_stop(sw);
        const SubGhzDevice* device = valkyrie_device_begin(dev);
        if(!device) {
            valkyrie_write_status("no-device");
            return;
        }
        bool ok = valkyrie_do_tx(device, path, (uint32_t)freq, preset);
        valkyrie_device_end(device);
        valkyrie_write_status(ok ? "ok" : "radio-fail");
        return;
    }
    valkyrie_write_status("bad-args");
}

// ====================== info screen (opened from Apps menu) ======================

typedef struct {
    FuriMessageQueue* queue;
} ValkyrieIoInfoCtx;

static void valkyrie_io_info_draw(Canvas* canvas, void* ctx) {
    UNUSED(ctx);
    canvas_clear(canvas);
    canvas_set_font(canvas, FontPrimary);
    canvas_draw_str(canvas, 2, 12, "Valkyrie IO");
    canvas_set_font(canvas, FontSecondary);
    canvas_draw_str(canvas, 2, 28, "Unified companion daemon:");
    canvas_draw_str(canvas, 2, 40, "CC1101 + Marauder UART");
    canvas_draw_str(canvas, 2, 51, "at the same time.");
    canvas_draw_str(canvas, 2, 63, "Press Back to exit.");
}

static void valkyrie_io_info_input(InputEvent* event, void* ctx) {
    ValkyrieIoInfoCtx* s = ctx;
    if(event->type == InputTypeShort) furi_message_queue_put(s->queue, event, 0);
}

static void valkyrie_io_show_info(void) {
    ValkyrieIoInfoCtx st = {.queue = furi_message_queue_alloc(8, sizeof(InputEvent))};
    Gui* gui = furi_record_open(RECORD_GUI);
    ViewPort* vp = view_port_alloc();
    view_port_draw_callback_set(vp, valkyrie_io_info_draw, &st);
    view_port_input_callback_set(vp, valkyrie_io_info_input, &st);
    gui_add_view_port(gui, vp, GuiLayerFullscreen);
    InputEvent event;
    while(furi_message_queue_get(st.queue, &event, FuriWaitForever) == FuriStatusOk) {
        if(event.key == InputKeyBack) break;
    }
    gui_remove_view_port(gui, vp);
    view_port_free(vp);
    furi_record_close(RECORD_GUI);
    furi_message_queue_free(st.queue);
}

// ====================== unified daemon ======================

int32_t valkyrie_io_app(void* p) {
    // Launched from the Apps menu with no arg -> explain and exit (it's a companion daemon).
    if(!p || ((const char*)p)[0] == '\0') {
        valkyrie_io_show_info();
        return 0;
    }

    RelayCtx ctx;
    ctx.rx = furi_stream_buffer_alloc(RX_STREAM_SZ, 1);

    Storage* storage = furi_record_open(RECORD_STORAGE);
    storage_common_mkdir(storage, VALKYRIE_DIR);

    // Disable the Expansion service (owns GPIO 13/14) before acquiring the USART, and
    // move the log/console off USART1 so FURI_LOG does not collide with pin 13. Restored
    // at cleanup (single exit path below).
    Expansion* expansion = furi_record_open(RECORD_EXPANSION);
    expansion_disable(expansion);
    furi_hal_serial_control_set_logging_config(FuriHalSerialIdLpuart, 230400);

    FuriHalSerialHandle* serial = furi_hal_serial_control_acquire(FuriHalSerialIdUsart);
    bool uart_ok = (serial != NULL);
    if(uart_ok) {
        furi_hal_serial_init(serial, UART_BAUD);
        furi_hal_serial_async_rx_start(serial, valkyrie_mar_on_irq, &ctx, false);
    }

    // clear stale control flags
    storage_simply_remove(storage, VALKYRIE_IO_STOP);
    storage_simply_remove(storage, VALKYRIE_MAR_STOP);
    storage_simply_remove(storage, VALKYRIE_IO_CMD);
    storage_simply_remove(storage, VALKYRIE_MAR_CMD);

    subghz_devices_init();

    SweepState sw = {0};
    bool mar_active = false;
    uint32_t mar_until = 0;
    FuriString* mar_out = NULL;
    uint32_t last_activity = furi_get_tick();
    const uint32_t idle_ticks = furi_ms_to_ticks(IDLE_MS);

    char cmdline[320];
    char marcmd[256];
    uint32_t mar_cap_ms = 0;
    uint8_t buf[128];

    while(true) {
        // 1) full-daemon stop
        if(storage_file_exists(storage, VALKYRIE_IO_STOP)) {
            storage_simply_remove(storage, VALKYRIE_IO_STOP);
            break;
        }

        // 2) board-stop (keep the daemon; just halt the board scan/attack)
        if(storage_file_exists(storage, VALKYRIE_MAR_STOP)) {
            storage_simply_remove(storage, VALKYRIE_MAR_STOP);
            if(uart_ok) {
                const char* st = "stopscan\n";
                furi_hal_serial_tx(serial, (const uint8_t*)st, strlen(st));
                furi_hal_serial_tx_wait_complete(serial);
            }
            if(mar_active) {
                valkyrie_write_mar_out(storage, mar_out);
                furi_string_free(mar_out);
                mar_out = NULL;
                mar_active = false;
            }
        }

        // 3) Sub-GHz command (consume it)
        if(valkyrie_read_io_cmd(storage, cmdline, sizeof(cmdline))) {
            storage_simply_remove(storage, VALKYRIE_IO_CMD);
            valkyrie_handle_io_cmd(storage, &sw, cmdline);
            last_activity = furi_get_tick();
        }

        // 4) one continuous sweep pass (interleaves with the relay below)
        if(sw.active && sw.device) {
            valkyrie_sweep_pass(storage, sw.device, sw.start, sw.stop, sw.step, sw.outpath);
            last_activity = furi_get_tick();
        }

        // 5) new Marauder command -> send to the board, open a capture window
        if(uart_ok && !mar_active && valkyrie_read_mar_cmd(storage, marcmd, sizeof(marcmd), &mar_cap_ms)) {
            storage_simply_remove(storage, VALKYRIE_MAR_CMD);
            while(furi_stream_buffer_receive(ctx.rx, buf, sizeof(buf), 0) > 0) {} // flush stale
            if(marcmd[0] != '\0') {
                furi_hal_serial_tx(serial, (const uint8_t*)marcmd, strlen(marcmd));
                furi_hal_serial_tx(serial, (const uint8_t*)"\n", 1);
                furi_hal_serial_tx_wait_complete(serial);
            }
            mar_out = furi_string_alloc();
            mar_until = furi_get_tick() + furi_ms_to_ticks(mar_cap_ms);
            mar_active = true;
            last_activity = furi_get_tick();
        }

        // 6) drain the board into the open capture; close it when the window elapses
        if(mar_active) {
            size_t n = furi_stream_buffer_receive(ctx.rx, buf, sizeof(buf), 0);
            for(size_t i = 0; i < n; i++) furi_string_push_back(mar_out, (char)buf[i]);
            if((int32_t)(furi_get_tick() - mar_until) >= 0 || furi_string_size(mar_out) >= OUT_CAP) {
                valkyrie_write_mar_out(storage, mar_out);
                furi_string_free(mar_out);
                mar_out = NULL;
                mar_active = false;
            }
            last_activity = furi_get_tick();
        }

        // 7) idle handling: nothing active -> short sleep + idle-timeout exit
        if(!sw.active && !mar_active) {
            if(furi_get_tick() - last_activity > idle_ticks) break;
            furi_delay_ms(60);
        } else {
            furi_delay_ms(1); // feed the watchdog between heavy passes
        }
    }

    // cleanup
    valkyrie_sweep_stop(&sw);
    if(mar_out) furi_string_free(mar_out);
    subghz_devices_deinit();
    if(uart_ok) {
        furi_hal_serial_async_rx_stop(serial);
        furi_hal_serial_deinit(serial);
        furi_hal_serial_control_release(serial);
    }
    furi_hal_serial_control_set_logging_config(FuriHalSerialIdUsart, 230400);
    expansion_enable(expansion);
    furi_record_close(RECORD_EXPANSION);
    furi_record_close(RECORD_STORAGE);
    furi_stream_buffer_free(ctx.rx);
    return 0;
}
