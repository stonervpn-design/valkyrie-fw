/**
 * Access ID Brute — LF (125 kHz) access-card ID sweeper.
 *
 * Emulates a range of access-card IDs in sequence to a reader. Point the Flipper's
 * LF antenna at the reader, set a base ID + count, and it steps through each ID
 * for a few frames apiece. Formats: EM4100 (Manchester) and HID Prox H10301 26-bit
 * (FSK2a RF/50). For HID the low 3 bytes of the base are facility (1) + card (2),
 * and the sweep increments the 16-bit card number with facility fixed.
 */
#include "accessid.h"
#include "accessid_emu.h"

#include <furi.h>
#include <gui/gui.h>
#include <gui/view_dispatcher.h>
#include <gui/view.h>
#include <gui/elements.h>
#include <gui/modules/byte_input.h>
#include <gui/modules/variable_item_list.h>
#include <notification/notification_messages.h>

#define TAG "AccessBrute"

/* EM4100 frame airtime: 64 bits * (64/125000)s ~= 32.77 ms. */
#define EM4100_FRAME_MS 33u
/* HID H10301 airtime: 96 encoded bits * ~50 carrier clocks / 125000 ~= 38.4 ms. */
#define HID_FRAME_MS 39u

typedef enum {
    ViewByteInput = 0,
    ViewConfig = 1,
    ViewTx = 2,
} ViewId;

static const char* const FORMAT_LBL[] = {"EM4100", "HID 26b"};
#define FORMAT_N (sizeof(FORMAT_LBL) / sizeof(FORMAT_LBL[0]))

static const uint32_t COUNTS[] = {256, 1024, 4096, 16384, 65536};
static const char* const COUNT_LBL[] = {"256", "1024", "4096", "16384", "65536"};
#define COUNT_N (sizeof(COUNTS) / sizeof(COUNTS[0]))

static const uint16_t FRAMES[] = {2, 4, 6, 10};
static const char* const FRAMES_LBL[] = {"2", "4", "6", "10"};
#define FRAMES_N (sizeof(FRAMES) / sizeof(FRAMES[0]))

#define ITEM_START_INDEX 3u

typedef struct {
    uint32_t k;
    uint32_t count;
    uint64_t cur_id;
    uint64_t base;
    uint32_t airtime_ms;
    uint8_t format_idx;
    bool done;
} TxModel;

typedef struct {
    Gui* gui;
    ViewDispatcher* vd;
    ByteInput* byte_input;
    VariableItemList* config;
    View* tx_view;
    NotificationApp* notif;
    FuriTimer* timer;
    AccessidEmu* emu;

    ViewId view_id;
    uint8_t base_bytes[ACCESSID_EM4100_DATA_SIZE];
    uint8_t count_idx;
    uint8_t frames_idx;
    uint8_t format_idx; /* 0 = EM4100, 1 = HID 26-bit */
} App;

static void go(App* app, ViewId v) {
    app->view_id = v;
    view_dispatcher_switch_to_view(app->vd, v);
}

static uint64_t base_id_from_bytes(const uint8_t b[ACCESSID_EM4100_DATA_SIZE]) {
    uint64_t id = 0;
    for(uint8_t i = 0; i < ACCESSID_EM4100_DATA_SIZE; i++) id = (id << 8) | b[i];
    return id;
}

/* ---- byte input ---- */
static void byte_input_done_cb(void* ctx) {
    App* app = ctx;
    go(app, ViewConfig);
}

/* ---- config ---- */
static void cfg_format_cb(VariableItem* item) {
    App* app = variable_item_get_context(item);
    app->format_idx = variable_item_get_current_value_index(item);
    variable_item_set_current_value_text(item, FORMAT_LBL[app->format_idx]);
    byte_input_set_header_text(
        app->byte_input,
        app->format_idx == 1 ? "HID base: ..FC CARD_hi CARD_lo" : "Base EM4100 ID (5 bytes)");
}
static void cfg_count_cb(VariableItem* item) {
    App* app = variable_item_get_context(item);
    app->count_idx = variable_item_get_current_value_index(item);
    variable_item_set_current_value_text(item, COUNT_LBL[app->count_idx]);
}
static void cfg_frames_cb(VariableItem* item) {
    App* app = variable_item_get_context(item);
    app->frames_idx = variable_item_get_current_value_index(item);
    variable_item_set_current_value_text(item, FRAMES_LBL[app->frames_idx]);
}

/* ---- transmit view ---- */
static void tx_draw_cb(Canvas* canvas, void* model) {
    TxModel* m = model;
    canvas_clear(canvas);
    canvas_set_font(canvas, FontPrimary);
    canvas_draw_str(canvas, 2, 10, "Access ID Brute");
    canvas_set_font(canvas, FontSecondary);

    char line[40];
    snprintf(
        line,
        sizeof(line),
        "%s  %lu IDs",
        m->format_idx == 1 ? "HID 26b" : "EM4100",
        (unsigned long)m->count);
    canvas_draw_str(canvas, 2, 22, line);

    if(m->format_idx == 1) {
        snprintf(
            line,
            sizeof(line),
            "FC %u  CN %u",
            (unsigned)((m->base >> 16) & 0xFFu), /* facility fixed */
            (unsigned)(m->cur_id & 0xFFFFu)); /* card swept */
    } else {
        snprintf(line, sizeof(line), "ID %010llX", (unsigned long long)m->cur_id);
    }
    canvas_draw_str(canvas, 2, 33, line);

    snprintf(line, sizeof(line), "%lu/%lu  ~%lus total", (unsigned long)m->k, (unsigned long)m->count, (unsigned long)(m->airtime_ms / 1000u));
    canvas_draw_str(canvas, 2, 44, line);

    float p = (m->count > 0) ? ((float)m->k / (float)m->count) : 0.0f;
    elements_progress_bar(canvas, 2, 48, 124, p);

    canvas_draw_str(canvas, 2, 62, m->done ? "Done - Back to exit" : "Emitting... Back=stop");
}

static void tx_timer_cb(void* ctx) {
    App* app = ctx;
    if(!app->emu) return;
    uint32_t k = accessid_emu_current_index(app->emu);
    uint64_t id = accessid_emu_current_id(app->emu);
    bool done = accessid_emu_is_done(app->emu);
    if(done) {
        accessid_emu_stop(app->emu);
        furi_timer_stop(app->timer);
        notification_message(app->notif, &sequence_success);
    }
    with_view_model(
        app->tx_view,
        TxModel * m,
        {
            m->k = k;
            m->cur_id = id;
            if(done) m->done = true;
        },
        true);
}

static bool tx_input_cb(InputEvent* event, void* ctx) {
    App* app = ctx;
    if(event->type == InputTypeShort && event->key == InputKeyBack) {
        furi_timer_stop(app->timer);
        accessid_emu_stop(app->emu);
        notification_message(app->notif, &sequence_reset_rgb);
        go(app, ViewConfig);
        return true;
    }
    return false;
}

static void start_brute(App* app) {
    uint64_t base = base_id_from_bytes(app->base_bytes);
    AccessidFormat format = app->format_idx == 1 ? ACCESSID_FMT_HID26 : ACCESSID_FMT_EM4100;
    uint32_t count = COUNTS[app->count_idx];
    uint16_t frames = FRAMES[app->frames_idx];
    uint32_t frame_ms = (format == ACCESSID_FMT_HID26) ? HID_FRAME_MS : EM4100_FRAME_MS;
    uint32_t airtime = count * frames * frame_ms;
    uint64_t show_id = (format == ACCESSID_FMT_HID26) ? (base & 0xFFFFFFu) : base;

    with_view_model(
        app->tx_view,
        TxModel * m,
        {
            m->k = 0;
            m->count = count;
            m->base = show_id;
            m->cur_id = show_id;
            m->airtime_ms = airtime;
            m->format_idx = app->format_idx;
            m->done = false;
        },
        true);
    go(app, ViewTx);

    accessid_emu_start(app->emu, format, base, count, frames);
    notification_message(app->notif, &sequence_blink_start_magenta);
    furi_timer_start(app->timer, furi_ms_to_ticks(150));
}

static void config_enter_cb(void* ctx, uint32_t index) {
    App* app = ctx;
    if(index == ITEM_START_INDEX) start_brute(app);
}

static bool nav_cb(void* ctx) {
    App* app = ctx;
    if(app->view_id == ViewConfig) {
        go(app, ViewByteInput);
        return true;
    }
    return false; /* byte input (or fallback) -> exit */
}

static App* app_alloc(void) {
    App* app = malloc(sizeof(App));
    memset(app, 0, sizeof(App));
    app->base_bytes[ACCESSID_EM4100_DATA_SIZE - 1] = 0x01; /* default base id = ...01 */
    app->count_idx = 1; /* 1024 */
    app->frames_idx = 1; /* 4 */

    app->gui = furi_record_open(RECORD_GUI);
    app->notif = furi_record_open(RECORD_NOTIFICATION);

    app->vd = view_dispatcher_alloc();
    view_dispatcher_set_event_callback_context(app->vd, app);
    view_dispatcher_set_navigation_event_callback(app->vd, nav_cb);

    app->byte_input = byte_input_alloc();
    byte_input_set_header_text(app->byte_input, "Base EM4100 ID (5 bytes)");
    byte_input_set_result_callback(
        app->byte_input, byte_input_done_cb, NULL, app, app->base_bytes, ACCESSID_EM4100_DATA_SIZE);
    view_dispatcher_add_view(app->vd, ViewByteInput, byte_input_get_view(app->byte_input));

    app->config = variable_item_list_alloc();
    VariableItem* item;
    item = variable_item_list_add(app->config, "Format", FORMAT_N, cfg_format_cb, app);
    variable_item_set_current_value_index(item, app->format_idx);
    variable_item_set_current_value_text(item, FORMAT_LBL[app->format_idx]);
    item = variable_item_list_add(app->config, "Count", COUNT_N, cfg_count_cb, app);
    variable_item_set_current_value_index(item, app->count_idx);
    variable_item_set_current_value_text(item, COUNT_LBL[app->count_idx]);
    item = variable_item_list_add(app->config, "Frames/ID", FRAMES_N, cfg_frames_cb, app);
    variable_item_set_current_value_index(item, app->frames_idx);
    variable_item_set_current_value_text(item, FRAMES_LBL[app->frames_idx]);
    variable_item_list_add(app->config, "Start >>", 1, NULL, app);
    variable_item_list_set_enter_callback(app->config, config_enter_cb, app);
    view_dispatcher_add_view(app->vd, ViewConfig, variable_item_list_get_view(app->config));

    app->tx_view = view_alloc();
    view_set_context(app->tx_view, app);
    view_allocate_model(app->tx_view, ViewModelTypeLocking, sizeof(TxModel));
    view_set_draw_callback(app->tx_view, tx_draw_cb);
    view_set_input_callback(app->tx_view, tx_input_cb);
    view_dispatcher_add_view(app->vd, ViewTx, app->tx_view);

    app->timer = furi_timer_alloc(tx_timer_cb, FuriTimerTypePeriodic, app);
    app->emu = accessid_emu_alloc();

    return app;
}

static void app_free(App* app) {
    furi_timer_stop(app->timer);
    furi_timer_free(app->timer);
    accessid_emu_free(app->emu);

    view_dispatcher_remove_view(app->vd, ViewByteInput);
    view_dispatcher_remove_view(app->vd, ViewConfig);
    view_dispatcher_remove_view(app->vd, ViewTx);
    byte_input_free(app->byte_input);
    variable_item_list_free(app->config);
    view_free(app->tx_view);
    view_dispatcher_free(app->vd);

    furi_record_close(RECORD_NOTIFICATION);
    furi_record_close(RECORD_GUI);
    free(app);
}

int32_t access_bruteforce_app(void* p) {
    UNUSED(p);
    App* app = app_alloc();
    view_dispatcher_attach_to_gui(app->vd, app->gui, ViewDispatcherTypeFullscreen);
    go(app, ViewByteInput);
    view_dispatcher_run(app->vd);
    app_free(app);
    return 0;
}
