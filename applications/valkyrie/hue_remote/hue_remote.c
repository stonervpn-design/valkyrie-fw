// ---------------------------------------------------------------------------
// Hue Remote (Valkyrie FAP)
// ---------------------------------------------------------------------------
// Controls Philips Hue bulbs through the CYD Hue proxy, reached via an ESP32
// Wi-Fi bridge on the Flipper GPIO UART (USART, pin 13=TX / 14=RX, 115200 8N1).
// The bridge speaks a tiny line protocol (see hue-bridge-esp32):
//   list -> OK <n> / BULB <name> <0|1> ... / END
//   state <name> -> STATE <name> <on> <bri> <color> <rssi>
//   set <name> on|off|bri <v>|color <p> -> SET <name> OK | ERR <msg>
//   wifi -> WIFI <ip> | WIFI DOWN
// Controls: Up/Down pick bulb, OK toggle power, Left/Right brightness -/+,
// hold OK cycle colour, Back exit.
//
// Each proxy op takes seconds (live BLE connect on the CYD), so the FAP holds a
// SINGLE pending action (latest-wins), not a queue — rapid taps can't pile up and
// march the light after you stop. Brightness is debounced so a burst of taps
// sends only the final value.
#include <furi.h>
#include <furi_hal_serial.h>
#include <furi_hal_serial_control.h>
#include <gui/gui.h>
#include <input/input.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

#define UART_BAUD 115200
#define RX_SZ 512
#define MAXB 8
#define LINE_MAX 128
#define BRI_DEBOUNCE_MS 350

static const char* const COLORS[] = {
    "warm", "cool", "white", "red", "orange", "yellow", "green", "cyan", "blue", "purple", "pink"};
#define NCOLORS (sizeof(COLORS) / sizeof(COLORS[0]))

typedef struct {
    char name[24];
    int on;   // -1 unknown, 0 off, 1 on
    int bri;  // -1 unknown, else 0..100
    char color[12];
    int rssi;
    bool known;
} Bulb;

typedef enum { CmdNone, CmdList, CmdWifi, CmdState, CmdSet } CmdType;

// One pending action, latest-wins. A new request overwrites the previous one, so
// the worker always applies the user's LATEST intent and backlog can't build up.
typedef struct {
    bool pending;
    CmdType type;
    int idx;         // bulb index for state/set
    char field[8];   // "on"/"off"/"bri"/"color"
    char val[12];
    uint32_t at;     // tick when requested (brightness debounce)
    bool debounce;
} Req;

typedef struct {
    Gui* gui;
    ViewPort* vp;
    FuriMutex* mtx;
    FuriHalSerialHandle* serial;
    FuriStreamBuffer* rx;
    FuriMessageQueue* input_q;
    FuriThread* worker;

    Bulb bulbs[MAXB];
    int count;
    int sel;
    char wifi[24];
    char status[48];
    bool busy;
    volatile bool exit;
    bool building; // true while a 'list' reply is being assembled

    Req req;
} HueApp;

// ---- serial rx (ISR) ------------------------------------------------------
static void hue_on_irq(FuriHalSerialHandle* h, FuriHalSerialRxEvent ev, void* ctx) {
    HueApp* a = ctx;
    if(ev & FuriHalSerialRxEventData) {
        uint8_t b = furi_hal_serial_async_rx(h);
        furi_stream_buffer_send(a->rx, &b, 1, 0);
    }
}

static int bulb_by_name(HueApp* a, const char* name) {
    for(int i = 0; i < a->count; i++)
        if(strncmp(a->bulbs[i].name, name, sizeof(a->bulbs[i].name)) == 0) return i;
    return -1;
}

// Parse one reply line into the model. Returns true if this line terminates the
// current command's reply (so the worker can stop waiting early).
static bool hue_handle_line(HueApp* a, const char* line, CmdType type) {
    bool terminal = false;
    furi_mutex_acquire(a->mtx, FuriWaitForever);
    if(strncmp(line, "WIFI ", 5) == 0) {
        strncpy(a->wifi, line + 5, sizeof(a->wifi) - 1);
        a->wifi[sizeof(a->wifi) - 1] = 0;
        if(type == CmdWifi) terminal = true;
    } else if(strncmp(line, "OK ", 3) == 0) {
        a->count = 0;
        a->building = true; // list is starting
    } else if(strncmp(line, "BULB ", 5) == 0) {
        char name[24] = {0};
        int on = 0;
        if(sscanf(line + 5, "%23s %d", name, &on) >= 1 && a->count < MAXB) {
            Bulb* b = &a->bulbs[a->count++];
            memset(b, 0, sizeof(*b));
            strncpy(b->name, name, sizeof(b->name) - 1);
            b->on = on ? 1 : 0;
            b->bri = -1;
            b->rssi = 0;
        }
    } else if(strncmp(line, "END", 3) == 0) {
        a->building = false;
        if(a->sel >= a->count) a->sel = a->count > 0 ? a->count - 1 : 0;
        if(type == CmdList) terminal = true;
    } else if(strncmp(line, "STATE ", 6) == 0) {
        char name[24] = {0}, color[12] = {0};
        int on = -1, bri = -1, rssi = 0;
        if(sscanf(line + 6, "%23s %d %d %11s %d", name, &on, &bri, color, &rssi) >= 1) {
            int i = bulb_by_name(a, name);
            if(i >= 0) {
                a->bulbs[i].on = on;
                a->bulbs[i].bri = bri;
                strncpy(a->bulbs[i].color, color, sizeof(a->bulbs[i].color) - 1);
                a->bulbs[i].rssi = rssi;
                a->bulbs[i].known = true;
            }
        }
        if(type == CmdState) terminal = true;
    } else if(strncmp(line, "SET ", 4) == 0) {
        snprintf(a->status, sizeof(a->status), "set ok");
        if(type == CmdSet) terminal = true;
    } else if(strncmp(line, "ERR ", 4) == 0) {
        snprintf(a->status, sizeof(a->status), "%.*s", (int)sizeof(a->status) - 1, line + 4);
        if(type == CmdSet || type == CmdState || type == CmdList) terminal = true;
    }
    furi_mutex_release(a->mtx);
    return terminal;
}

// ---- request slot (latest-wins) -------------------------------------------
static void hue_request(HueApp* a, CmdType type, int idx, const char* field, const char* val, bool debounce) {
    furi_mutex_acquire(a->mtx, FuriWaitForever);
    a->req.pending = true;
    a->req.type = type;
    a->req.idx = idx;
    a->req.field[0] = 0;
    a->req.val[0] = 0;
    if(field) { strncpy(a->req.field, field, sizeof(a->req.field) - 1); a->req.field[sizeof(a->req.field) - 1] = 0; }
    if(val) { strncpy(a->req.val, val, sizeof(a->req.val) - 1); a->req.val[sizeof(a->req.val) - 1] = 0; }
    a->req.at = furi_get_tick();
    a->req.debounce = debounce;
    furi_mutex_release(a->mtx);
}

// ---- execute one request: send + collect the reply ------------------------
static void hue_do(HueApp* a, Req r) {
    char out[64];
    furi_mutex_acquire(a->mtx, FuriWaitForever);
    if((r.type == CmdState || r.type == CmdSet) && (r.idx < 0 || r.idx >= a->count)) {
        furi_mutex_release(a->mtx);
        return;
    }
    switch(r.type) {
    case CmdList: strcpy(out, "list"); break;
    case CmdWifi: strcpy(out, "wifi"); break;
    case CmdState: snprintf(out, sizeof(out), "state %s", a->bulbs[r.idx].name); break;
    case CmdSet:
        if(strcmp(r.field, "on") == 0 || strcmp(r.field, "off") == 0)
            snprintf(out, sizeof(out), "set %s %s", a->bulbs[r.idx].name, r.field);
        else
            snprintf(out, sizeof(out), "set %s %s %s", a->bulbs[r.idx].name, r.field, r.val);
        break;
    default: furi_mutex_release(a->mtx); return;
    }
    a->busy = true;
    furi_mutex_release(a->mtx);
    if(a->vp) view_port_update(a->vp);

    uint8_t buf[64];
    while(furi_stream_buffer_receive(a->rx, buf, sizeof(buf), 0) > 0) {
    }
    furi_hal_serial_tx(a->serial, (const uint8_t*)out, strlen(out));
    furi_hal_serial_tx(a->serial, (const uint8_t*)"\n", 1);
    furi_hal_serial_tx_wait_complete(a->serial);

    uint32_t window_ms = (r.type == CmdSet || r.type == CmdState) ? 18000 : 5000;
    const uint32_t start = furi_get_tick();
    const uint32_t dur = furi_ms_to_ticks(window_ms);
    char line[LINE_MAX];
    size_t llen = 0;
    bool done = false;
    while(!done && !a->exit && (uint32_t)(furi_get_tick() - start) < dur) {
        size_t n = furi_stream_buffer_receive(a->rx, buf, sizeof(buf), furi_ms_to_ticks(50));
        for(size_t i = 0; i < n; i++) {
            char ch = (char)buf[i];
            if(ch == '\n' || ch == '\r') {
                if(llen > 0) {
                    line[llen] = 0;
                    if(hue_handle_line(a, line, r.type)) done = true;
                    llen = 0;
                }
            } else if(llen < LINE_MAX - 1) {
                line[llen++] = ch;
            }
        }
    }

    furi_mutex_acquire(a->mtx, FuriWaitForever);
    a->busy = false;
    furi_mutex_release(a->mtx);
    if(a->vp) view_port_update(a->vp);
}

// ---- worker: init queries, then service the single request slot -----------
static int32_t hue_worker(void* context) {
    HueApp* a = context;
    if(a->serial) {
        Req w = {.type = CmdWifi};
        hue_do(a, w);
        Req l = {.type = CmdList};
        hue_do(a, l);
    }
    while(!a->exit) {
        furi_delay_ms(80);
        if(!a->serial) continue;

        Req r;
        bool go = false;
        furi_mutex_acquire(a->mtx, FuriWaitForever);
        if(a->req.pending) {
            uint32_t age = (uint32_t)(furi_get_tick() - a->req.at);
            if(!a->req.debounce || age >= furi_ms_to_ticks(BRI_DEBOUNCE_MS)) {
                r = a->req;
                a->req.pending = false;
                go = true;
            }
        }
        furi_mutex_release(a->mtx);
        if(!go) continue;

        hue_do(a, r);

        // After a successful change, read the bulb's real state back — but only if the
        // user hasn't already queued a newer action (latest-wins; never fight the user).
        if(r.type == CmdSet && !a->exit) {
            furi_mutex_acquire(a->mtx, FuriWaitForever);
            if(!a->req.pending) {
                a->req.pending = true;
                a->req.type = CmdState;
                a->req.idx = r.idx;
                a->req.field[0] = 0;
                a->req.val[0] = 0;
                a->req.debounce = false;
                a->req.at = furi_get_tick();
            }
            furi_mutex_release(a->mtx);
        }
    }
    return 0;
}

// ---- drawing --------------------------------------------------------------
static void hue_draw(Canvas* canvas, void* context) {
    HueApp* a = context;
    furi_mutex_acquire(a->mtx, FuriWaitForever);

    canvas_clear(canvas);
    canvas_set_font(canvas, FontPrimary);
    canvas_draw_str(canvas, 2, 10, "Hue Remote");
    canvas_set_font(canvas, FontSecondary);
    char top[24];
    if(a->busy)
        snprintf(top, sizeof(top), "...");
    else
        snprintf(top, sizeof(top), "%s", a->wifi[0] ? a->wifi : "no wifi");
    canvas_draw_str_aligned(canvas, 126, 9, AlignRight, AlignBottom, top);

    if(a->count == 0) {
        canvas_draw_str(canvas, 2, 30, a->status[0] ? a->status : "No bulbs. Check bridge/Wi-Fi.");
        canvas_draw_str(canvas, 2, 62, "Back: exit   OK: retry");
        furi_mutex_release(a->mtx);
        return;
    }

    Bulb* b = &a->bulbs[a->sel];
    char l[64];
    snprintf(l, sizeof(l), "%d/%d %s", a->sel + 1, a->count, b->name);
    canvas_set_font(canvas, FontPrimary);
    canvas_draw_str(canvas, 2, 24, l);
    canvas_set_font(canvas, FontSecondary);

    snprintf(l, sizeof(l), "Power: %s", b->on == 1 ? "ON" : (b->on == 0 ? "OFF" : "?"));
    canvas_draw_str(canvas, 2, 36, l);

    canvas_draw_str(canvas, 2, 48, "Bri");
    int bx = 24, bw = 80, by = 42, bh = 7;
    canvas_draw_frame(canvas, bx, by, bw, bh);
    if(b->bri >= 0) {
        int fillw = (bw - 2) * b->bri / 100;
        if(fillw > 0) canvas_draw_box(canvas, bx + 1, by + 1, fillw, bh - 2);
        snprintf(l, sizeof(l), "%d%%", b->bri);
    } else {
        snprintf(l, sizeof(l), "?");
    }
    canvas_draw_str(canvas, bx + bw + 3, by + bh, l);

    snprintf(l, sizeof(l), "Colour: %s", b->color[0] ? b->color : "-");
    canvas_draw_str(canvas, 2, 60, l);
    if(b->rssi != 0) {
        snprintf(l, sizeof(l), "%ddBm", b->rssi);
        canvas_draw_str_aligned(canvas, 126, 60, AlignRight, AlignBottom, l);
    }

    furi_mutex_release(a->mtx);
}

static void hue_input(InputEvent* event, void* context) {
    HueApp* a = context;
    furi_message_queue_put(a->input_q, event, 0);
}

// ---- app ------------------------------------------------------------------
int32_t hue_remote_app(void* p) {
    UNUSED(p);
    HueApp* a = malloc(sizeof(HueApp));
    memset(a, 0, sizeof(HueApp));
    a->mtx = furi_mutex_alloc(FuriMutexTypeNormal);
    a->rx = furi_stream_buffer_alloc(RX_SZ, 1);
    a->input_q = furi_message_queue_alloc(16, sizeof(InputEvent));
    strcpy(a->status, "connecting bridge...");

    a->gui = furi_record_open(RECORD_GUI);
    a->vp = view_port_alloc();
    view_port_draw_callback_set(a->vp, hue_draw, a);
    view_port_input_callback_set(a->vp, hue_input, a);
    gui_add_view_port(a->gui, a->vp, GuiLayerFullscreen);

    a->serial = furi_hal_serial_control_acquire(FuriHalSerialIdUsart);
    if(a->serial) {
        furi_hal_serial_init(a->serial, UART_BAUD);
        furi_hal_serial_async_rx_start(a->serial, hue_on_irq, a, false);
    } else {
        snprintf(a->status, sizeof(a->status), "UART busy (close other GPIO app)");
    }

    a->worker = furi_thread_alloc_ex("HueWorker", 2048, hue_worker, a);
    furi_thread_start(a->worker);

    int color_idx = 0;
    InputEvent ev;
    bool run = true;
    while(run) {
        if(furi_message_queue_get(a->input_q, &ev, FuriWaitForever) != FuriStatusOk) continue;
        if(ev.type != InputTypeShort && ev.type != InputTypeLong) continue;

        furi_mutex_acquire(a->mtx, FuriWaitForever);
        int count = a->count;
        int sel = a->sel;
        int bri = (count > 0) ? a->bulbs[sel].bri : -1;
        int on = (count > 0) ? a->bulbs[sel].on : -1;
        furi_mutex_release(a->mtx);

        if(ev.key == InputKeyBack) {
            run = false;
        } else if(count == 0) {
            if(ev.key == InputKeyOk) hue_request(a, CmdList, 0, NULL, NULL, false);
        } else if(ev.key == InputKeyUp) {
            furi_mutex_acquire(a->mtx, FuriWaitForever);
            a->sel = (a->sel - 1 + count) % count;
            sel = a->sel;
            furi_mutex_release(a->mtx);
            hue_request(a, CmdState, sel, NULL, NULL, false);
            view_port_update(a->vp);
        } else if(ev.key == InputKeyDown) {
            furi_mutex_acquire(a->mtx, FuriWaitForever);
            a->sel = (a->sel + 1) % count;
            sel = a->sel;
            furi_mutex_release(a->mtx);
            hue_request(a, CmdState, sel, NULL, NULL, false);
            view_port_update(a->vp);
        } else if(ev.key == InputKeyOk && ev.type == InputTypeShort) {
            bool turnOn = !(on == 1);
            hue_request(a, CmdSet, sel, turnOn ? "on" : "off", NULL, false);
        } else if(ev.key == InputKeyOk && ev.type == InputTypeLong) {
            color_idx = (color_idx + 1) % NCOLORS;
            hue_request(a, CmdSet, sel, "color", COLORS[color_idx], false);
        } else if(ev.key == InputKeyLeft || ev.key == InputKeyRight) {
            int base = (bri < 0) ? 50 : bri;
            int nv = base + (ev.key == InputKeyRight ? 10 : -10);
            if(nv < 0) nv = 0;
            if(nv > 100) nv = 100;
            char vs[8];
            snprintf(vs, sizeof(vs), "%d", nv);
            furi_mutex_acquire(a->mtx, FuriWaitForever);
            a->bulbs[sel].bri = nv; // optimistic: bar moves now; the send is debounced
            furi_mutex_release(a->mtx);
            hue_request(a, CmdSet, sel, "bri", vs, true);
            view_port_update(a->vp);
        }
    }

    a->exit = true;
    furi_thread_join(a->worker);
    furi_thread_free(a->worker);

    if(a->serial) {
        furi_hal_serial_async_rx_stop(a->serial);
        furi_hal_serial_deinit(a->serial);
        furi_hal_serial_control_release(a->serial);
    }
    gui_remove_view_port(a->gui, a->vp);
    view_port_free(a->vp);
    furi_record_close(RECORD_GUI);

    furi_message_queue_free(a->input_q);
    furi_stream_buffer_free(a->rx);
    furi_mutex_free(a->mtx);
    free(a);
    return 0;
}
