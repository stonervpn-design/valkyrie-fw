
#include <furi.h>
#include <furi_hal.h>
#include <storage/storage.h>
#include <gui/gui.h>
#include <gui/view_port.h>
#include <input/input.h>
#include <nfc/nfc.h>
#include <nfc/nfc_device.h>
#include <nfc/nfc_scanner.h>
#include <nfc/nfc_poller.h>
#include <nfc/nfc_listener.h>
#include <nfc/protocols/mf_ultralight/mf_ultralight.h>
#include <nfc/protocols/mf_ultralight/mf_ultralight_poller.h>

#include <toolbox/protocols/protocol_dict.h>
#include "lfrfid/lfrfid_worker.h"
#include "lfrfid/lfrfid_dict_file.h"
#include "lfrfid/protocols/lfrfid_protocols.h"

#include <valkyrie_nfc_io_icons.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TAG "ValkyrieNfcIO"
#define VALKYRIE_NFC_STATUS EXT_PATH("apps_data/valkyrie_companion/nfc_status.txt")

static void valkyrie_nfc_write_status(const char* s) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    storage_simply_mkdir(storage, EXT_PATH("apps_data"));
    storage_simply_mkdir(storage, EXT_PATH("apps_data/valkyrie_companion"));
    File* f = storage_file_alloc(storage);
    if(storage_file_open(f, VALKYRIE_NFC_STATUS, FSAM_WRITE, FSOM_CREATE_ALWAYS)) {
        storage_file_write(f, s, strlen(s));
        storage_file_close(f);
    }
    storage_file_free(f);
    furi_record_close(RECORD_STORAGE);
}

static const char* valkyrie_nfc_read_hf(const char* out_path);
static const char* valkyrie_nfc_emu_hf(const char* file_path, uint32_t ms);
static const char* valkyrie_nfc_write_hf(const char* file_path);
static const char* valkyrie_lf_read(const char* out_path);
static const char* valkyrie_lf_emu(const char* file_path, uint32_t ms);
static const char* valkyrie_lf_write(const char* file_path);

typedef struct {
    FuriMessageQueue* queue;
} ValkyrieInfoCtx;

static void valkyrie_info_draw(Canvas* canvas, void* ctx) {
    UNUSED(ctx);
    canvas_clear(canvas);
    canvas_draw_icon(canvas, 2, 4, &I_valkyrie_32x32);
    canvas_set_font(canvas, FontPrimary);
    canvas_draw_str(canvas, 36, 15, "Valkyrie NFC IO");
    canvas_set_font(canvas, FontSecondary);
    canvas_draw_str(canvas, 36, 27, "Companion bridge");
    canvas_draw_str(canvas, 2, 45, "Runs when the Valkyrie app");
    canvas_draw_str(canvas, 2, 55, "sends an NFC / RFID job.");
    canvas_draw_str(canvas, 2, 64, "Press Back to exit");
}

static void valkyrie_info_input(InputEvent* event, void* ctx) {
    ValkyrieInfoCtx* s = ctx;
    if(event->type == InputTypeShort) furi_message_queue_put(s->queue, event, 0);
}

static void valkyrie_show_info(void) {
    ValkyrieInfoCtx st = {.queue = furi_message_queue_alloc(8, sizeof(InputEvent))};
    Gui* gui = furi_record_open(RECORD_GUI);
    ViewPort* vp = view_port_alloc();
    view_port_draw_callback_set(vp, valkyrie_info_draw, &st);
    view_port_input_callback_set(vp, valkyrie_info_input, &st);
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

int32_t valkyrie_nfc_io_app(void* p) {
    const char* args = (const char*)p;
    if(!args || args[0] == '\0') {
        valkyrie_show_info();
        return 0;
    }

    char mode[12] = {0};
    char path[256] = {0};
    unsigned long ms = 0;
    int n = sscanf(args, "%11s %255s %lu", mode, path, &ms);

    const char* status;
    if(n >= 2 && strcmp(mode, "READ_HF") == 0) {
        status = valkyrie_nfc_read_hf(path);
    } else if(n >= 2 && strcmp(mode, "EMU_HF") == 0) {
        status = valkyrie_nfc_emu_hf(path, ms ? (uint32_t)ms : 30000);
    } else if(n >= 2 && strcmp(mode, "WRITE_HF") == 0) {
        status = valkyrie_nfc_write_hf(path);
    } else if(n >= 2 && strcmp(mode, "READ_LF") == 0) {
        status = valkyrie_lf_read(path);
    } else if(n >= 2 && strcmp(mode, "EMU_LF") == 0) {
        status = valkyrie_lf_emu(path, ms ? (uint32_t)ms : 30000);
    } else if(n >= 2 && strcmp(mode, "WRITE_LF") == 0) {
        status = valkyrie_lf_write(path);
    } else {
        status = "bad-args";
    }

    valkyrie_nfc_write_status(status);
    return 0;
}

static NfcCommand valkyrie_listener_cb(NfcGenericEvent event, void* context) {
    UNUSED(event);
    UNUSED(context);
    return NfcCommandContinue;
}

static const char* valkyrie_nfc_emu_hf(const char* file_path, uint32_t ms) {
    NfcDevice* dev = nfc_device_alloc();
    const char* status = "no-tag";
    if(nfc_device_load(dev, file_path)) {
        NfcProtocol protocol = nfc_device_get_protocol(dev);
        const NfcDeviceData* data = nfc_device_get_data(dev, protocol);
        Nfc* nfc = nfc_alloc();
        NfcListener* listener = nfc_listener_alloc(nfc, protocol, data);
        nfc_listener_start(listener, valkyrie_listener_cb, NULL);
        uint32_t start = furi_get_tick();
        while((furi_get_tick() - start) < furi_ms_to_ticks(ms)) {
            furi_delay_ms(50);
        }
        nfc_listener_stop(listener);
        nfc_listener_free(listener);
        nfc_free(nfc);
        status = "ok";
    } else {
        status = "bad-args";
    }
    nfc_device_free(dev);
    return status;
}

typedef struct {
    FuriEventFlag* flags;
    NfcProtocol protocol;
    bool detected;
} ValkyrieScanCtx;

#define VALKYRIE_SCAN_FLAG (1u << 0)

static void valkyrie_scanner_cb(NfcScannerEvent event, void* context) {
    ValkyrieScanCtx* ctx = context;
    if(event.type == NfcScannerEventTypeDetected && event.data.protocol_num > 0 &&
       !ctx->detected) {
        ctx->protocol = event.data.protocols[0];
        ctx->detected = true;
        furi_event_flag_set(ctx->flags, VALKYRIE_SCAN_FLAG);
    }
}

static NfcCommand valkyrie_poller_cb(NfcGenericEvent event, void* context) {
    UNUSED(event);
    UNUSED(context);
    return NfcCommandContinue;
}

static const char* valkyrie_nfc_read_hf(const char* out_path) {
    Nfc* nfc = nfc_alloc();
    ValkyrieScanCtx sctx = {.flags = furi_event_flag_alloc(), .protocol = 0, .detected = false};

    NfcScanner* scanner = nfc_scanner_alloc(nfc);
    nfc_scanner_start(scanner, valkyrie_scanner_cb, &sctx);
    furi_event_flag_wait(sctx.flags, VALKYRIE_SCAN_FLAG, FuriFlagWaitAny, 3000);
    nfc_scanner_stop(scanner);
    nfc_scanner_free(scanner);

    const char* status = "no-tag";
    if(sctx.detected) {
        NfcPoller* poller = nfc_poller_alloc(nfc, sctx.protocol);
        nfc_poller_start(poller, valkyrie_poller_cb, &sctx);
        furi_delay_ms(1500);
        nfc_poller_stop(poller);
        const NfcDeviceData* data = nfc_poller_get_data(poller);
        NfcDevice* dev = nfc_device_alloc();
        nfc_device_set_data(dev, sctx.protocol, data);
        nfc_poller_free(poller);
        if(nfc_device_save(dev, out_path)) status = "ok";
        else status = "write-failed";
        nfc_device_free(dev);
    }

    furi_event_flag_free(sctx.flags);
    nfc_free(nfc);
    return status;
}

typedef struct {
    FuriEventFlag* flags;
    const MfUltralightData* wdata;
    bool ok;
} ValkyrieMfuWrCtx;

#define VALKYRIE_HFW_FLAG (1u << 0)

static NfcCommand valkyrie_mfu_write_cb(NfcGenericEvent event, void* context) {
    ValkyrieMfuWrCtx* ctx = context;
    if(event.protocol != NfcProtocolMfUltralight) return NfcCommandContinue;
    MfUltralightPollerEvent* e = event.event_data;
    switch(e->type) {
    case MfUltralightPollerEventTypeRequestMode:
        e->data->poller_mode = MfUltralightPollerModeWrite;
        return NfcCommandContinue;
    case MfUltralightPollerEventTypeRequestWriteData:
        e->data->write_data = ctx->wdata;
        return NfcCommandContinue;
    case MfUltralightPollerEventTypeWriteSuccess:
        ctx->ok = true;
        furi_event_flag_set(ctx->flags, VALKYRIE_HFW_FLAG);
        return NfcCommandStop;
    case MfUltralightPollerEventTypeWriteFail:
        ctx->ok = false;
        furi_event_flag_set(ctx->flags, VALKYRIE_HFW_FLAG);
        return NfcCommandStop;
    default:
        return NfcCommandContinue;
    }
}

static const char* valkyrie_nfc_write_hf(const char* file_path) {
    NfcDevice* dev = nfc_device_alloc();
    const char* status = "bad-args";
    if(nfc_device_load(dev, file_path)) {
        NfcProtocol protocol = nfc_device_get_protocol(dev);
        if(protocol != NfcProtocolMfUltralight) {
            status = "not-writable";
        } else {
            const MfUltralightData* wdata = nfc_device_get_data(dev, NfcProtocolMfUltralight);
            Nfc* nfc = nfc_alloc();
            NfcPoller* poller = nfc_poller_alloc(nfc, NfcProtocolMfUltralight);
            ValkyrieMfuWrCtx ctx = {.flags = furi_event_flag_alloc(), .wdata = wdata, .ok = false};
            nfc_poller_start(poller, valkyrie_mfu_write_cb, &ctx);
            uint32_t flags =
                furi_event_flag_wait(ctx.flags, VALKYRIE_HFW_FLAG, FuriFlagWaitAny, 8000);
            nfc_poller_stop(poller);
            nfc_poller_free(poller);
            nfc_free(nfc);
            if(flags & VALKYRIE_HFW_FLAG) {
                status = ctx.ok ? "ok" : "write-failed";
            } else {
                status = "no-tag";
            }
            furi_event_flag_free(ctx.flags);
        }
    }
    nfc_device_free(dev);
    return status;
}

#define VALKYRIE_LF_FLAG (1u << 0)

typedef struct {
    FuriEventFlag* flags;
    ProtocolId protocol;
} ValkyrieLfRxCtx;

static void valkyrie_lf_read_cb(LFRFIDWorkerReadResult result, ProtocolId protocol, void* context) {
    ValkyrieLfRxCtx* ctx = context;
    if(result == LFRFIDWorkerReadDone) {
        ctx->protocol = protocol;
        furi_event_flag_set(ctx->flags, VALKYRIE_LF_FLAG);
    }
}

typedef struct {
    FuriEventFlag* flags;
    LFRFIDWorkerWriteResult result;
} ValkyrieLfWrCtx;

static void valkyrie_lf_write_cb(LFRFIDWorkerWriteResult result, void* context) {
    ValkyrieLfWrCtx* ctx = context;
    ctx->result = result;
    furi_event_flag_set(ctx->flags, VALKYRIE_LF_FLAG);
}

static const char* valkyrie_lf_read(const char* out_path) {
    ProtocolDict* dict = protocol_dict_alloc(lfrfid_protocols, LFRFIDProtocolMax);
    LFRFIDWorker* worker = lfrfid_worker_alloc(dict);
    ValkyrieLfRxCtx ctx = {.flags = furi_event_flag_alloc(), .protocol = PROTOCOL_NO};
    lfrfid_worker_start_thread(worker);
    lfrfid_worker_read_start(worker, LFRFIDWorkerReadTypeAuto, valkyrie_lf_read_cb, &ctx);
    furi_event_flag_wait(ctx.flags, VALKYRIE_LF_FLAG, FuriFlagWaitAny, 5000);
    lfrfid_worker_stop(worker);
    lfrfid_worker_stop_thread(worker);

    const char* status = "no-tag";
    if(ctx.protocol != PROTOCOL_NO) {
        status = lfrfid_dict_file_save(dict, ctx.protocol, out_path) ? "ok" : "write-failed";
    }
    lfrfid_worker_free(worker);
    protocol_dict_free(dict);
    furi_event_flag_free(ctx.flags);
    return status;
}

static const char* valkyrie_lf_emu(const char* file_path, uint32_t ms) {
    ProtocolDict* dict = protocol_dict_alloc(lfrfid_protocols, LFRFIDProtocolMax);
    ProtocolId protocol = lfrfid_dict_file_load(dict, file_path);
    const char* status;
    if(protocol == PROTOCOL_NO) {
        status = "bad-args";
    } else {
        LFRFIDWorker* worker = lfrfid_worker_alloc(dict);
        lfrfid_worker_start_thread(worker);
        lfrfid_worker_emulate_start(worker, (LFRFIDProtocol)protocol);
        uint32_t start = furi_get_tick();
        while((furi_get_tick() - start) < furi_ms_to_ticks(ms)) furi_delay_ms(50);
        lfrfid_worker_stop(worker);
        lfrfid_worker_stop_thread(worker);
        lfrfid_worker_free(worker);
        status = "ok";
    }
    protocol_dict_free(dict);
    return status;
}

static const char* valkyrie_lf_write(const char* file_path) {
    ProtocolDict* dict = protocol_dict_alloc(lfrfid_protocols, LFRFIDProtocolMax);
    ProtocolId protocol = lfrfid_dict_file_load(dict, file_path);
    const char* status;
    if(protocol == PROTOCOL_NO) {
        status = "bad-args";
    } else {
        LFRFIDWorker* worker = lfrfid_worker_alloc(dict);
        ValkyrieLfWrCtx ctx = {.flags = furi_event_flag_alloc(), .result = LFRFIDWorkerWriteTooLongToWrite};
        lfrfid_worker_start_thread(worker);
        lfrfid_worker_write_start(worker, (LFRFIDProtocol)protocol, valkyrie_lf_write_cb, &ctx);
        furi_event_flag_wait(ctx.flags, VALKYRIE_LF_FLAG, FuriFlagWaitAny, 12000);
        lfrfid_worker_stop(worker);
        lfrfid_worker_stop_thread(worker);
        lfrfid_worker_free(worker);
        switch(ctx.result) {
        case LFRFIDWorkerWriteOK:
            status = "ok";
            break;
        case LFRFIDWorkerWriteProtocolCannotBeWritten:
        case LFRFIDWorkerWriteFobCannotBeWritten:
            status = "not-writable";
            break;
        default:
            status = "write-failed";
            break;
        }
        furi_event_flag_free(ctx.flags);
    }
    protocol_dict_free(dict);
    return status;
}
