/*
 * Intertechno V3 (new self-learning) remote for serial 0x26227A.
 *
 * Static protocol, so the whole remote is reconstructable from two captures:
 * the 26-bit serial is fixed and every command is serial + group + state +
 * 4-bit channel. This app TXes the exact Intertechno V3 OOK waveform
 * (verified byte-exact against the captured Ch14-On frame 0x09889E91) for any
 * channel/state, plus a Chaos Mode that sweeps all 16 channels On then Off in
 * a loop until stopped.
 *
 * Wire layout of the 32-bit word (matches lib/subghz/protocols/intertechno_v3.c):
 *   bits 31..6 : serial / house id (26)
 *   bit  5     : group ("All") flag
 *   bit  4     : state (1 = On, 0 = Off)
 *   bits 3..0  : channel, stored INVERTED (decoder reads (~data)&0xF)
 *
 * Waveform: sync (H te, L 10*te), then 32 bits MSB-first, each as two
 * half-bits -- logical 0 = H L H L_long, logical 1 = H L_long H L -- then a
 * long terminating gap. te = 275us, long = 1375us.
 */

#include <furi.h>
#include <furi_hal.h>
#include <gui/gui.h>
#include <input/input.h>
#include <notification/notification_messages.h>
#include <toolbox/level_duration.h>
#include <subghz/devices/cc1101_configs.h>
#include "radio_device_loader.h"

#define TAG "IntertechnoRemote"

/* --- fixed remote identity (recovered from the captures) --- */
#define ITT_SERIAL    0x26227AUL /* 26-bit house id */
#define ITT_FREQUENCY 433920000UL /* Intertechno nominal (receivers are wideband) */

/* --- waveform timing (us) --- */
#define ITT_TE     275U
#define ITT_LONG   1375U
#define ITT_SYNC_L (ITT_TE * 10U) /* 2750 */
#define ITT_GAP    (ITT_TE * 37U) /* 10175 terminating / inter-frame gap */
#define ITT_REPS   4U

#define ITT_MAX_LD 160U /* sync(2) + 32*4 + terminal(2) = 132 */
#define ITT_CHAOS_STEPS 32U /* 16 channels On, then 16 Off */

typedef struct {
    Gui* gui;
    ViewPort* view_port;
    FuriMessageQueue* input_queue;
    NotificationApp* notifications;
    FuriMutex* mutex;

    bool running;
    uint8_t channel; /* 0..15, the displayed channel value */
    bool last_ok; /* last manual TX accepted by the radio/region */
    bool last_failed;

    bool chaos; /* chaos mode active */
    uint8_t chaos_step; /* 0..31 */

    /* set by input handler, consumed by the main loop outside the mutex */
    bool tx_request;
    uint32_t tx_data;

    LevelDuration ld[ITT_MAX_LD];
    size_t ld_count;
    size_t ld_index;
    uint8_t tx_rep;
} IttApp;

/* Build the 32-bit wire word for a channel (0..15) + state, or the group
 * (All) command when group is true. Channel is stored inverted on the wire. */
static uint32_t itt_word(uint8_t channel, bool on, bool group) {
    uint32_t d = (ITT_SERIAL << 6) | ((group ? 1UL : 0UL) << 5) | ((on ? 1UL : 0UL) << 4);
    d |= group ? 0x0UL : ((~(uint32_t)channel) & 0xFUL);
    return d & 0xFFFFFFFFUL;
}

/* Render one Intertechno V3 frame into the LevelDuration buffer. */
static size_t itt_build(LevelDuration* out, size_t cap, uint32_t data) {
    size_t n = 0;
    if(n + 2 > cap) return n;
    out[n++] = level_duration_make(true, ITT_TE); /* sync high */
    out[n++] = level_duration_make(false, ITT_SYNC_L); /* sync low */
    for(int8_t i = 31; i >= 0; i--) {
        if(n + 4 > cap) return n;
        bool bit = ((data >> i) & 1U) != 0U;
        /* 0 = H te, L te, H te, L long ; 1 = H te, L long, H te, L te */
        out[n++] = level_duration_make(true, ITT_TE);
        out[n++] = level_duration_make(false, bit ? ITT_LONG : ITT_TE);
        out[n++] = level_duration_make(true, ITT_TE);
        out[n++] = level_duration_make(false, bit ? ITT_TE : ITT_LONG);
    }
    if(n + 2 > cap) return n;
    out[n++] = level_duration_make(true, ITT_TE); /* starts the terminating slot */
    out[n++] = level_duration_make(false, ITT_GAP); /* long gap = frame end / repeat sep */
    return n;
}

static LevelDuration itt_tx_yield(void* ctx) {
    IttApp* app = ctx;
    if(app->ld_index >= app->ld_count) {
        app->tx_rep++;
        if(app->tx_rep >= ITT_REPS) return level_duration_reset();
        app->ld_index = 0;
    }
    return app->ld[app->ld_index++];
}

/* Transmit one word (blocking, ~ITT_REPS frames). Mirrors the clemsa-mv12
 * remote's radio sequence: auto external CC1101, else internal. */
static bool itt_transmit(IttApp* app, uint32_t data) {
    app->ld_count = itt_build(app->ld, ITT_MAX_LD, data);
    app->ld_index = 0;
    app->tx_rep = 0;

    if(!furi_hal_subghz_is_frequency_valid(ITT_FREQUENCY)) return false;

    const SubGhzDevice* device =
        radio_device_loader_set(NULL, SubGhzRadioDeviceTypeExternalCC1101);
    if(!device) return false;

    furi_hal_power_suppress_charge_enter();

    subghz_devices_reset(device);
    subghz_devices_idle(device);
    subghz_devices_load_preset(
        device,
        FuriHalSubGhzPresetCustom,
        (uint8_t*)subghz_device_cc1101_preset_ook_650khz_async_regs);
    subghz_devices_set_frequency(device, ITT_FREQUENCY);
    const GpioPin* g0 = subghz_devices_get_data_gpio(device);
    furi_hal_gpio_init(g0, GpioModeOutputPushPull, GpioPullNo, GpioSpeedLow);
    furi_hal_gpio_write(g0, false);

    bool ok = subghz_devices_set_tx(device);
    if(ok) {
        if(subghz_devices_start_async_tx(device, itt_tx_yield, app)) {
            uint32_t timeout_ms = ITT_REPS * 100U + 1000U;
            uint32_t waited = 0;
            while(!subghz_devices_is_async_complete_tx(device) && waited < timeout_ms) {
                furi_delay_ms(5);
                waited += 5;
            }
            subghz_devices_stop_async_tx(device);
        } else {
            ok = false;
        }
    }

    subghz_devices_idle(device);
    subghz_devices_sleep(device);
    radio_device_loader_end(device);
    furi_hal_power_suppress_charge_exit();
    return ok;
}

/* ------------------------------------------------------------------- drawing */
static void itt_draw_callback(Canvas* canvas, void* ctx) {
    IttApp* app = ctx;
    furi_mutex_acquire(app->mutex, FuriWaitForever);

    char buf[32];
    canvas_clear(canvas);
    canvas_set_color(canvas, ColorBlack);

    canvas_set_font(canvas, FontPrimary);
    canvas_draw_str_aligned(canvas, 64, 11, AlignCenter, AlignBottom, "Intertechno Remote");

    canvas_set_font(canvas, FontSecondary);
    snprintf(buf, sizeof(buf), "Serial 0x%06lX", (unsigned long)ITT_SERIAL);
    canvas_draw_str_aligned(canvas, 64, 22, AlignCenter, AlignBottom, buf);

    if(app->chaos) {
        canvas_set_font(canvas, FontPrimary);
        snprintf(
            buf,
            sizeof(buf),
            "CHAOS %s Ch%u",
            (app->chaos_step < 16U) ? "ON " : "OFF",
            (unsigned)(app->chaos_step & 0x0FU));
        canvas_draw_str_aligned(canvas, 64, 38, AlignCenter, AlignBottom, buf);
        canvas_set_font(canvas, FontSecondary);
        canvas_draw_str_aligned(
            canvas, 64, 50, AlignCenter, AlignBottom, "sweeping all channels");
        canvas_draw_str_aligned(canvas, 64, 63, AlignCenter, AlignBottom, "OK/Back: stop");
    } else {
        canvas_set_font(canvas, FontPrimary);
        snprintf(buf, sizeof(buf), "Channel %u", (unsigned)app->channel);
        canvas_draw_str_aligned(canvas, 64, 38, AlignCenter, AlignBottom, buf);

        canvas_set_font(canvas, FontSecondary);
        if(app->last_failed) {
            canvas_draw_str_aligned(canvas, 64, 50, AlignCenter, AlignBottom, "TX refused (region?)");
        } else {
            canvas_draw_str_aligned(
                canvas, 64, 50, AlignCenter, AlignBottom, "U/D chan  L/R off/on");
        }
        canvas_draw_str_aligned(
            canvas, 64, 63, AlignCenter, AlignBottom, "OK:chaos  hold L/R:All");
    }

    furi_mutex_release(app->mutex);
}

static void itt_input_callback(InputEvent* event, void* ctx) {
    FuriMessageQueue* queue = ctx;
    furi_message_queue_put(queue, event, FuriWaitForever);
}

/* Returns true when a manual transmit was queued (app->tx_data set). */
static bool itt_handle_input(IttApp* app, InputEvent* event) {
    bool transmit = false;
    furi_mutex_acquire(app->mutex, FuriWaitForever);

    if(event->type == InputTypeShort || event->type == InputTypeRepeat) {
        switch(event->key) {
        case InputKeyUp:
            if(!app->chaos) app->channel = (app->channel + 1U) & 0x0FU;
            break;
        case InputKeyDown:
            if(!app->chaos) app->channel = (app->channel + 15U) & 0x0FU;
            break;
        case InputKeyRight:
            if(!app->chaos) {
                app->tx_data = itt_word(app->channel, true, false);
                transmit = true;
            }
            break;
        case InputKeyLeft:
            if(!app->chaos) {
                app->tx_data = itt_word(app->channel, false, false);
                transmit = true;
            }
            break;
        case InputKeyOk:
            app->chaos = !app->chaos;
            app->chaos_step = 0;
            app->last_failed = false;
            break;
        case InputKeyBack:
            if(app->chaos)
                app->chaos = false;
            else
                app->running = false;
            break;
        default:
            break;
        }
    } else if(event->type == InputTypeLong && !app->chaos) {
        /* hold Left/Right = All Off / All On (group command) */
        if(event->key == InputKeyRight) {
            app->tx_data = itt_word(0, true, true);
            transmit = true;
        } else if(event->key == InputKeyLeft) {
            app->tx_data = itt_word(0, false, true);
            transmit = true;
        }
    }

    furi_mutex_release(app->mutex);
    return transmit;
}

/* ---------------------------------------------------------------------- main */
int32_t intertechno_remote_app(void* p) {
    UNUSED(p);

    IttApp* app = malloc(sizeof(IttApp));
    app->running = true;
    app->channel = 14; /* Ch14 = the captured On frame, as a sensible default */
    app->last_ok = false;
    app->last_failed = false;
    app->chaos = false;
    app->chaos_step = 0;
    app->tx_request = false;
    app->tx_data = 0;
    app->ld_count = 0;
    app->ld_index = 0;
    app->tx_rep = 0;

    subghz_devices_init();

    app->mutex = furi_mutex_alloc(FuriMutexTypeNormal);
    app->input_queue = furi_message_queue_alloc(8, sizeof(InputEvent));
    app->notifications = furi_record_open(RECORD_NOTIFICATION);

    app->view_port = view_port_alloc();
    view_port_draw_callback_set(app->view_port, itt_draw_callback, app);
    view_port_input_callback_set(app->view_port, itt_input_callback, app->input_queue);

    app->gui = furi_record_open(RECORD_GUI);
    gui_add_view_port(app->gui, app->view_port, GuiLayerFullscreen);

    InputEvent event;
    while(app->running) {
        bool chaos_now;
        uint8_t step;
        furi_mutex_acquire(app->mutex, FuriWaitForever);
        chaos_now = app->chaos;
        step = app->chaos_step;
        furi_mutex_release(app->mutex);

        if(chaos_now) {
            /* step 0..15 = channel On, 16..31 = channel Off */
            uint8_t ch = step & 0x0FU;
            bool on = step < 16U;
            notification_message(app->notifications, &sequence_blink_start_magenta);
            itt_transmit(app, itt_word(ch, on, false));
            notification_message(app->notifications, &sequence_blink_stop);

            furi_mutex_acquire(app->mutex, FuriWaitForever);
            if(app->chaos) app->chaos_step = (uint8_t)((app->chaos_step + 1U) % ITT_CHAOS_STEPS);
            furi_mutex_release(app->mutex);
            view_port_update(app->view_port);

            /* service input between frames so chaos can be stopped */
            if(furi_message_queue_get(app->input_queue, &event, 60) == FuriStatusOk) {
                itt_handle_input(app, &event);
                view_port_update(app->view_port);
            }
            continue;
        }

        if(furi_message_queue_get(app->input_queue, &event, 100) != FuriStatusOk) continue;

        bool transmit = itt_handle_input(app, &event);
        view_port_update(app->view_port);

        if(transmit) {
            uint32_t data;
            furi_mutex_acquire(app->mutex, FuriWaitForever);
            data = app->tx_data;
            furi_mutex_release(app->mutex);

            notification_message(app->notifications, &sequence_blink_start_magenta);
            bool ok = itt_transmit(app, data);
            notification_message(app->notifications, &sequence_blink_stop);
            if(!ok) notification_message(app->notifications, &sequence_error);

            furi_mutex_acquire(app->mutex, FuriWaitForever);
            app->last_ok = ok;
            app->last_failed = !ok;
            furi_mutex_release(app->mutex);
            view_port_update(app->view_port);
        }
    }

    gui_remove_view_port(app->gui, app->view_port);
    view_port_free(app->view_port);
    furi_record_close(RECORD_GUI);
    furi_record_close(RECORD_NOTIFICATION);
    furi_message_queue_free(app->input_queue);
    furi_mutex_free(app->mutex);

    subghz_devices_deinit();
    free(app);

    return 0;
}
