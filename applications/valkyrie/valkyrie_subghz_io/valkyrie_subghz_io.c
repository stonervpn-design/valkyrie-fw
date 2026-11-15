// Valkyrie SubGHz IO
//
// Headless EXTERNAL app. The Valkyrie companion app (FlipperRf.kt) launches it over
// the storage/app RPC with an argument string, to run ONE radio operation on the
// Flipper's CC1101 (internal or external) and then exit. No GUI, no reboot.
//
//   RX <freqHz> <dev> <ms> <outfile> <preset>
//       capture raw OOK/FSK for <ms> ms, write a Flipper RAW .sub to <outfile>.
//   TX <file> <freqHz> <dev> <preset>
//       replay the RAW .sub at <file> live via the CC1101.
//
//   dev:    0 = internal, 1 = external CC1101, 2 = auto (external if present)
//   preset: 0 = AM270, 1 = AM650, 2 = FM238, 3 = FM476
//
// The RAW capture helper (subghz_protocol_raw_save_to_file_*) can only write into
// the firmware's SUBGHZ_RAW_FOLDER, so RX records to a temp file there and then
// copies the bytes to <outfile> (where the companion app reads them from).

#include <furi.h>
#include <furi_hal.h>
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

#define TAG "ValkyrieSubghzIO"

// Temp RAW capture target inside the firmware's RAW folder (helper forces it there).
#define VALKYRIE_RX_TMP_NAME "valkyrie_io_rx"
#define VALKYRIE_RX_TMP_PATH EXT_PATH("subghz/valkyrie_io_rx.sub")

// preset index -> firmware preset enum (matches FlipperRf: 0=AM270 1=AM650 2=FM238 3=FM476)
// 4 = Pandora 2-FSK (dev ~47.6 kHz) custom preset, see VALKYRIE_PRESET_PANDORA_2FSK below.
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

// Pandora 2-FSK custom CC1101 preset (dev ~47.6 kHz) — the exact regs the native
// Pandora emulator uses (Flipper subghz 2fsk_dev47_6khz_async). Loaded for preset idx 4.
static const uint8_t VALKYRIE_PRESET_PANDORA_2FSK[] = {
    0x02, 0x0D, 0x0B, 0x06, 0x08, 0x32, 0x07, 0x04, 0x14, 0x00, 0x13, 0x02, 0x12, 0x04,
    0x11, 0x83, 0x10, 0x67, 0x15, 0x47, 0x18, 0x18, 0x19, 0x16, 0x1D, 0x91, 0x1C, 0x00,
    0x1B, 0x07, 0x20, 0xFB, 0x22, 0x10, 0x21, 0x56, 0x00, 0x00, 0xC0, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00,
};

// Load the preset for an index: idx 4 = Pandora 2-FSK custom regs; else a stock preset.
static void valkyrie_load_preset(const SubGhzDevice* device, int idx) {
    if(idx == 4) {
        subghz_devices_load_preset(
            device, FuriHalSubGhzPresetCustom, (uint8_t*)VALKYRIE_PRESET_PANDORA_2FSK);
    } else {
        subghz_devices_load_preset(device, valkyrie_preset_enum(idx), NULL);
    }
}

// Short preset name for the RAW save header. subghz_protocol_raw_save_to_file_init()
// runs this through subghz_block_generic_get_preset_name(), which maps the SHORT
// form ("AM650"...) to the full "FuriHalSubGhzPreset..." string written to the .sub;
// anything else falls through to "...Custom". So pass the short form here.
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

// Select and initialise the radio. dev: 0=int 1=ext 2=auto. Returns a begun device or NULL.
static const SubGhzDevice* valkyrie_device_begin(int dev) {
    const SubGhzDevice* device = NULL;
    if(dev == 1 || dev == 2) {
        // Try external; the helper powers OTG and calls subghz_devices_begin() on success.
        device = radio_device_loader_set(NULL, SubGhzRadioDeviceTypeExternalCC1101);
        if(device && radio_device_loader_is_external(device)) {
            return device; // external, already begun
        }
        // Fell back to internal (external absent) — begin it below.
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

// Copy the captured temp .sub to the path the companion app expects to read.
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

// Write the op result token to the companion's status file so a launched-but-failed
// op is reported to the phone, not assumed. Written for every op outcome.
static void valkyrie_write_status(const char* token) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    storage_common_mkdir(storage, EXT_PATH("apps_data/valkyrie_companion"));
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

    bool ok = subghz_protocol_raw_save_to_file_init((SubGhzProtocolDecoderRAW*)raw, VALKYRIE_RX_TMP_NAME, &preset);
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
        // Hand the capture to the companion app's requested path.
        ok = valkyrie_copy_file(VALKYRIE_RX_TMP_PATH, outpath);
    }

    furi_string_free(preset.name);
    subghz_worker_free(worker);
    subghz_protocol_decoder_raw_free(raw);
    subghz_environment_free(env);
    return ok;
}

// Read the first `bufsize-1` bytes of a file as a NUL-terminated string (the .sub
// header — Preset / Custom_preset_data — lives well within the first KB).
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

// TX preset: honor the .sub's own embedded custom preset (arbitrary deviation / regs,
// incl. 2-FSK), else fall back to the CLI preset index. A malformed custom block falls
// back too (valkyrie_sub_preset_parse returns false) — never TX on an undefined preset.
static void valkyrie_load_tx_preset(const SubGhzDevice* device, const char* path, int preset_idx) {
    char head[2048];
    ValkyriePreset fp;
    // valkyrie_sub_preset_parse fills fp regardless of return: custom regs win, else the .sub's own
    // standard Preset: name (so a captured AM270/FM238/FM476 replays on its real modulation), else
    // the CLI preset index.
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
        // Let the worker buffer the first lines before the async TX pulls from it.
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

// SWEEP: step the CC1101 across [start,stop] by step Hz, reading RSSI at each channel, and write
// "<freqHz> <rssi_dbm>\n" per line to outpath. Powers the companion's Spectrum Analyzer / Freq
// Finder. Returns false on open/radio failure.
// Read RSSI on the current channel with a short settle + 4-sample MAX-HOLD. A single snapshot
// misses bursty/intermittent transmitters (the carrier may be off during that one read); taking
// the max of a few closely-spaced samples catches them and gives a steadier noise floor.
static float valkyrie_rssi_maxhold(const SubGhzDevice* device) {
    furi_delay_ms(3); // let the AGC/RSSI settle after the retune
    float best = -127.0f;
    for(int i = 0; i < 4; i++) {
        float r = subghz_devices_get_rssi(device);
        if(r > best) best = r;
        if(i < 3) furi_delay_ms(1);
    }
    return best;
}

// One full sweep pass -> write "<freqHz> <rssi_dbm>\n" per line to outpath (truncating). ok on success.
static bool valkyrie_sweep_pass(
    Storage* storage,
    const SubGhzDevice* device,
    uint32_t start,
    uint32_t stop,
    uint32_t step,
    const char* outpath) {
    File* f = storage_file_alloc(storage);
    bool ok = storage_file_open(f, outpath, FSAM_WRITE, FSOM_CREATE_ALWAYS);
    if(ok) {
        char line[48];
        // Per-channel: idle -> retune -> enter RX -> settle+sample. Mirrors the Flipper Frequency
        // Analyzer. (Re-tuning under a running async RX worker faulted the app before any output.)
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

// Does the stop-flag file exist? (Continuous sweeps poll this between passes so the phone can halt
// them without killing the loader.)
static bool valkyrie_stop_requested(Storage* storage, const char* stopf) {
    File* f = storage_file_alloc(storage);
    bool exists = storage_file_open(f, stopf, FSAM_READ, FSOM_OPEN_EXISTING);
    storage_file_close(f);
    storage_file_free(f);
    return exists;
}

// SWEEP driver. passes==1: one pass then exit (the proven one-shot; writes io_status at end).
// passes<=0: CONTINUOUS — keep re-sweeping + rewriting outpath until "<outpath>.stop" appears (the
// phone launches this once for a smooth live display, then drops the stop flag). Capped for safety.
static bool valkyrie_do_sweep(
    const SubGhzDevice* device,
    uint32_t start,
    uint32_t stop,
    uint32_t step,
    const char* outpath,
    int passes) {
    if(step == 0 || stop < start) return false;
    subghz_devices_reset(device);
    subghz_devices_idle(device);
    subghz_devices_load_preset(device, FuriHalSubGhzPresetOok650Async, NULL); // wide BW for RSSI

    Storage* storage = furi_record_open(RECORD_STORAGE);
    char stopf[300];
    snprintf(stopf, sizeof(stopf), "%s.stop", outpath);
    storage_simply_remove(storage, stopf); // clear any stale stop flag from a previous run

    bool ok = false;
    uint32_t cap = (passes <= 0) ? 6000u : (uint32_t)passes; // continuous: hard cap (~tens of min)
    for(uint32_t i = 0; i < cap; i++) {
        ok = valkyrie_sweep_pass(storage, device, start, stop, step, outpath);
        if(!ok) break;
        if(passes == 1) break;
        if(valkyrie_stop_requested(storage, stopf)) break;
        furi_delay_ms(1); // feed the watchdog between passes
    }
    storage_simply_remove(storage, stopf);
    subghz_devices_idle(device);
    furi_record_close(RECORD_STORAGE);
    return ok;
}

// Info screen when opened directly from the Apps menu (no args) — this is a
// headless helper the companion launches with arguments, so it would otherwise
// just flash and close.
typedef struct {
    FuriMessageQueue* queue;
} ValkyrieSgInfoCtx;

static void valkyrie_sg_info_draw(Canvas* canvas, void* ctx) {
    UNUSED(ctx);
    canvas_clear(canvas);
    canvas_set_font(canvas, FontPrimary);
    canvas_draw_str(canvas, 2, 12, "Valkyrie SubGHz IO");
    canvas_set_font(canvas, FontSecondary);
    canvas_draw_str(canvas, 2, 28, "Companion helper app.");
    canvas_draw_str(canvas, 2, 40, "Runs automatically when the");
    canvas_draw_str(canvas, 2, 51, "Valkyrie phone app sends a job.");
    canvas_draw_str(canvas, 2, 63, "Press Back to exit.");
}

static void valkyrie_sg_info_input(InputEvent* event, void* ctx) {
    ValkyrieSgInfoCtx* s = ctx;
    if(event->type == InputTypeShort) furi_message_queue_put(s->queue, event, 0);
}

static void valkyrie_sg_show_info(void) {
    ValkyrieSgInfoCtx st = {.queue = furi_message_queue_alloc(8, sizeof(InputEvent))};
    Gui* gui = furi_record_open(RECORD_GUI);
    ViewPort* vp = view_port_alloc();
    view_port_draw_callback_set(vp, valkyrie_sg_info_draw, &st);
    view_port_input_callback_set(vp, valkyrie_sg_info_input, &st);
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

int32_t valkyrie_subghz_io_app(void* p) {
    const char* args = (const char*)p;
    if(!args || args[0] == '\0') {
        valkyrie_sg_show_info(); // opened from the Apps menu — explain instead of flash+exit
        return 0;
    }

    char mode[8] = {0};
    if(sscanf(args, "%7s", mode) != 1) {
        FURI_LOG_E(TAG, "bad args: %s", args);
        valkyrie_write_status("bad-args");
        return -1;
    }

    subghz_devices_init();
    int32_t rc = 0;

    if(strcmp(mode, "RX") == 0) {
        unsigned long freq = 0, ms = 0;
        int dev = 0, preset = 1;
        char outpath[256] = {0};
        int n = sscanf(args, "%*s %lu %d %lu %255s %d", &freq, &dev, &ms, outpath, &preset);
        if(n >= 4) {
            if(ms == 0) ms = 4000;
            const SubGhzDevice* device = valkyrie_device_begin(dev);
            if(device) {
                bool ok = valkyrie_do_rx(device, (uint32_t)freq, preset, (uint32_t)ms, outpath);
                valkyrie_device_end(device);
                rc = ok ? 0 : -2;
            } else {
                rc = -3;
            }
        } else {
            FURI_LOG_E(TAG, "RX parse fail (%d): %s", n, args);
            rc = -1;
        }
    } else if(strcmp(mode, "TX") == 0) {
        unsigned long freq = 0;
        int dev = 0, preset = 1;
        char path[256] = {0};
        int n = sscanf(args, "%*s %255s %lu %d %d", path, &freq, &dev, &preset);
        if(n >= 3) {
            const SubGhzDevice* device = valkyrie_device_begin(dev);
            if(device) {
                bool ok = valkyrie_do_tx(device, path, (uint32_t)freq, preset);
                valkyrie_device_end(device);
                rc = ok ? 0 : -2;
            } else {
                rc = -3;
            }
        } else {
            FURI_LOG_E(TAG, "TX parse fail (%d): %s", n, args);
            rc = -1;
        }
    } else if(strcmp(mode, "SWEEP") == 0) {
        unsigned long start = 0, stop = 0, step = 0;
        int dev = 0, passes = 1;
        char outpath[256] = {0};
        // optional 6th arg: passes. omitted/1 = one-shot (back-compat); 0 = continuous until stop flag.
        int n = sscanf(args, "%*s %lu %lu %lu %d %255s %d", &start, &stop, &step, &dev, outpath, &passes);
        if(n >= 5) {
            if(n < 6) passes = 1;
            const SubGhzDevice* device = valkyrie_device_begin(dev);
            if(device) {
                bool ok = valkyrie_do_sweep(
                    device, (uint32_t)start, (uint32_t)stop, (uint32_t)step, outpath, passes);
                valkyrie_device_end(device);
                rc = ok ? 0 : -2;
            } else {
                rc = -3;
            }
        } else {
            FURI_LOG_E(TAG, "SWEEP parse fail (%d): %s", n, args);
            rc = -1;
        }
    } else {
        FURI_LOG_E(TAG, "unknown mode: %s", mode);
        rc = -1;
    }

    valkyrie_write_status(valkyrie_status_token(rc));
    subghz_devices_deinit();
    return rc;
}
