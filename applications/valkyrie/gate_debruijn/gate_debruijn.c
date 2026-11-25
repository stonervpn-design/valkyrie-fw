/**
 * Gate De Bruijn — fixed-code OOK brute forcer.
 *
 * Transmits a De Bruijn sequence so every N-symbol fixed code is presented with
 * ~N times fewer symbols than naive frame-by-frame dialing. Fixed-code only:
 * useless against rolling-code gates (KeeLoq / Somfy etc.) by design.
 */
#include "gate_debruijn_tx.h"
#include "debruijn.h"

#include <furi.h>
#include <gui/gui.h>
#include <gui/view_dispatcher.h>
#include <gui/view.h>
#include <gui/elements.h>
#include <gui/modules/variable_item_list.h>
#include <notification/notification_messages.h>

#define TAG "GateDebruijn"

typedef enum {
    ViewConfig = 0,
    ViewTx = 1,
} ViewId;

/* ---- config option tables ---- */
static const uint32_t FREQS[] = {433920000, 315000000, 390000000, 868350000};
static const char* const FREQ_LABELS[] = {"433.92", "315.00", "390.00", "868.35"};
#define FREQ_COUNT (sizeof(FREQS) / sizeof(FREQS[0]))

static const uint8_t KS[] = {2, 3};
static const char* const K_LABELS[] = {"Binary", "Tri 0/1/F"};
#define K_COUNT (sizeof(KS) / sizeof(KS[0]))

#define N_MIN 4u
#define N_MAX 16u
#define N_COUNT (N_MAX - N_MIN + 1u)

static const uint32_t TES[] = {200, 250, 300, 350, 400, 450, 500};
static const char* const TE_LABELS[] = {"200", "250", "300", "350", "400", "450", "500"};
#define TE_COUNT (sizeof(TES) / sizeof(TES[0]))

static const uint16_t PASSES[] = {1, 2, 3, 5, 10};
static const char* const PASS_LABELS[] = {"1", "2", "3", "5", "10"};
#define PASS_COUNT (sizeof(PASSES) / sizeof(PASSES[0]))

#define ITEM_START_INDEX 5u

typedef struct {
    float progress;
    uint16_t pass;
    uint16_t passes;
    uint32_t codes;
    uint32_t freq;
    uint8_t k;
    uint8_t n;
    uint32_t airtime_ms;
    bool done;
    bool error;
    char err[48];
} TxModel;

typedef struct {
    Gui* gui;
    ViewDispatcher* vd;
    VariableItemList* config;
    View* tx_view;
    NotificationApp* notif;
    FuriTimer* timer;
    GateDebruijnTx* tx;

    uint8_t freq_idx;
    uint8_t k_idx;
    uint8_t n_idx; /* 0..N_COUNT-1 -> N = N_MIN + idx */
    uint8_t te_idx;
    uint8_t passes_idx;
} App;

/* ---------- config change callbacks ---------- */
static void cfg_freq_cb(VariableItem* item) {
    App* app = variable_item_get_context(item);
    uint8_t i = variable_item_get_current_value_index(item);
    app->freq_idx = i;
    variable_item_set_current_value_text(item, FREQ_LABELS[i]);
}
static void cfg_k_cb(VariableItem* item) {
    App* app = variable_item_get_context(item);
    uint8_t i = variable_item_get_current_value_index(item);
    app->k_idx = i;
    variable_item_set_current_value_text(item, K_LABELS[i]);
}
static void cfg_n_cb(VariableItem* item) {
    App* app = variable_item_get_context(item);
    uint8_t i = variable_item_get_current_value_index(item);
    app->n_idx = i;
    char buf[8];
    snprintf(buf, sizeof(buf), "%u", (unsigned)(N_MIN + i));
    variable_item_set_current_value_text(item, buf);
}
static void cfg_te_cb(VariableItem* item) {
    App* app = variable_item_get_context(item);
    uint8_t i = variable_item_get_current_value_index(item);
    app->te_idx = i;
    variable_item_set_current_value_text(item, TE_LABELS[i]);
}
static void cfg_passes_cb(VariableItem* item) {
    App* app = variable_item_get_context(item);
    uint8_t i = variable_item_get_current_value_index(item);
    app->passes_idx = i;
    variable_item_set_current_value_text(item, PASS_LABELS[i]);
}

/* ---------- transmit view ---------- */
static void tx_draw_cb(Canvas* canvas, void* model) {
    TxModel* m = model;
    canvas_clear(canvas);
    canvas_set_font(canvas, FontPrimary);
    canvas_draw_str(canvas, 2, 10, "Gate De Bruijn");
    canvas_set_font(canvas, FontSecondary);

    if(m->error) {
        canvas_draw_str(canvas, 2, 28, "Error:");
        elements_multiline_text_aligned(canvas, 2, 38, AlignLeft, AlignTop, m->err);
        canvas_draw_str(canvas, 2, 62, "Back to return");
        return;
    }

    char line[40];
    snprintf(
        line,
        sizeof(line),
        "%lu.%02lu MHz %s N=%u",
        m->freq / 1000000UL,
        (m->freq % 1000000UL) / 10000UL,
        m->k == 2 ? "bin" : "tri",
        (unsigned)m->n);
    canvas_draw_str(canvas, 2, 22, line);

    snprintf(line, sizeof(line), "%lu codes  ~%lums", (unsigned long)m->codes, (unsigned long)m->airtime_ms);
    canvas_draw_str(canvas, 2, 33, line);

    snprintf(line, sizeof(line), "pass %u/%u", (unsigned)m->pass, (unsigned)m->passes);
    canvas_draw_str(canvas, 2, 44, line);

    elements_progress_bar(canvas, 2, 48, 124, m->progress);

    canvas_draw_str(canvas, 2, 62, m->done ? "Done - Back to exit" : "TX... Back to stop");
}

static void tx_timer_cb(void* ctx) {
    App* app = ctx;
    if(!app->tx) return;

    float progress = gate_debruijn_tx_progress(app->tx);
    uint16_t pass = gate_debruijn_tx_current_pass(app->tx);
    bool complete = gate_debruijn_tx_is_complete(app->tx);

    if(complete) {
        gate_debruijn_tx_stop(app->tx);
        furi_timer_stop(app->timer);
        notification_message(app->notif, &sequence_success);
        progress = 1.0f;
    }

    with_view_model(
        app->tx_view,
        TxModel * m,
        {
            m->progress = progress;
            m->pass = pass;
            if(complete) m->done = true;
        },
        true);
}

static bool tx_input_cb(InputEvent* event, void* ctx) {
    App* app = ctx;
    if(event->type == InputTypeShort && event->key == InputKeyBack) {
        furi_timer_stop(app->timer);
        if(app->tx) gate_debruijn_tx_stop(app->tx);
        notification_message(app->notif, &sequence_reset_rgb);
        view_dispatcher_switch_to_view(app->vd, ViewConfig);
        return true;
    }
    return false;
}

static void start_transmission(App* app) {
    if(app->tx) {
        gate_debruijn_tx_free(app->tx);
        app->tx = NULL;
    }

    GateDebruijnTxConfig cfg = {
        .frequency = FREQS[app->freq_idx],
        .k = KS[app->k_idx],
        .n = (uint8_t)(N_MIN + app->n_idx),
        .te_us = TES[app->te_idx],
        .passes = PASSES[app->passes_idx],
    };

    app->tx = gate_debruijn_tx_alloc(&cfg);

    bool error = false;
    char err[48] = {0};
    uint32_t codes = 0, airtime = 0;
    if(!app->tx) {
        error = true;
        snprintf(err, sizeof(err), "Seq too large\nfor %s N=%u", K_LABELS[app->k_idx], cfg.n);
    } else {
        codes = (uint32_t)gate_debruijn_tx_codes(app->tx);
        airtime = gate_debruijn_tx_airtime_ms(app->tx);
    }

    with_view_model(
        app->tx_view,
        TxModel * m,
        {
            m->progress = 0.0f;
            m->pass = 1;
            m->passes = cfg.passes;
            m->codes = codes;
            m->freq = cfg.frequency;
            m->k = cfg.k;
            m->n = cfg.n;
            m->airtime_ms = airtime;
            m->done = false;
            m->error = error;
            strncpy(m->err, err, sizeof(m->err) - 1);
            m->err[sizeof(m->err) - 1] = '\0';
        },
        true);

    view_dispatcher_switch_to_view(app->vd, ViewTx);
    if(error) return;

    if(!gate_debruijn_tx_start(app->tx)) {
        with_view_model(
            app->tx_view,
            TxModel * m,
            {
                m->error = true;
                strncpy(m->err, "TX failed / not\nallowed here", sizeof(m->err) - 1);
            },
            true);
        return;
    }
    notification_message(app->notif, &sequence_blink_start_magenta);
    furi_timer_start(app->timer, furi_ms_to_ticks(100));
}

static void config_enter_cb(void* ctx, uint32_t index) {
    App* app = ctx;
    if(index == ITEM_START_INDEX) start_transmission(app);
}

static bool nav_cb(void* ctx) {
    App* app = ctx;
    /* Back from the config list exits the app. */
    view_dispatcher_stop(app->vd);
    return false;
}

static void build_config(App* app) {
    VariableItem* item;

    item = variable_item_list_add(app->config, "Frequency MHz", FREQ_COUNT, cfg_freq_cb, app);
    variable_item_set_current_value_index(item, app->freq_idx);
    variable_item_set_current_value_text(item, FREQ_LABELS[app->freq_idx]);

    item = variable_item_list_add(app->config, "Alphabet", K_COUNT, cfg_k_cb, app);
    variable_item_set_current_value_index(item, app->k_idx);
    variable_item_set_current_value_text(item, K_LABELS[app->k_idx]);

    item = variable_item_list_add(app->config, "Code length N", N_COUNT, cfg_n_cb, app);
    variable_item_set_current_value_index(item, app->n_idx);
    {
        char buf[8];
        snprintf(buf, sizeof(buf), "%u", (unsigned)(N_MIN + app->n_idx));
        variable_item_set_current_value_text(item, buf);
    }

    item = variable_item_list_add(app->config, "te (us)", TE_COUNT, cfg_te_cb, app);
    variable_item_set_current_value_index(item, app->te_idx);
    variable_item_set_current_value_text(item, TE_LABELS[app->te_idx]);

    item = variable_item_list_add(app->config, "Passes", PASS_COUNT, cfg_passes_cb, app);
    variable_item_set_current_value_index(item, app->passes_idx);
    variable_item_set_current_value_text(item, PASS_LABELS[app->passes_idx]);

    variable_item_list_add(app->config, "Start >>", 1, NULL, app);

    variable_item_list_set_enter_callback(app->config, config_enter_cb, app);
}

static App* app_alloc(void) {
    App* app = malloc(sizeof(App));
    memset(app, 0, sizeof(App));

    /* defaults: 433.92, binary, N=12, te=350, passes=3 */
    app->freq_idx = 0;
    app->k_idx = 0;
    app->n_idx = 12 - N_MIN;
    app->te_idx = 3;
    app->passes_idx = 2;

    app->gui = furi_record_open(RECORD_GUI);
    app->notif = furi_record_open(RECORD_NOTIFICATION);

    app->vd = view_dispatcher_alloc();
    view_dispatcher_set_event_callback_context(app->vd, app);
    view_dispatcher_set_navigation_event_callback(app->vd, nav_cb);

    app->config = variable_item_list_alloc();
    build_config(app);
    view_dispatcher_add_view(app->vd, ViewConfig, variable_item_list_get_view(app->config));

    app->tx_view = view_alloc();
    view_set_context(app->tx_view, app);
    view_allocate_model(app->tx_view, ViewModelTypeLocking, sizeof(TxModel));
    view_set_draw_callback(app->tx_view, tx_draw_cb);
    view_set_input_callback(app->tx_view, tx_input_cb);
    view_dispatcher_add_view(app->vd, ViewTx, app->tx_view);

    app->timer = furi_timer_alloc(tx_timer_cb, FuriTimerTypePeriodic, app);

    return app;
}

static void app_free(App* app) {
    furi_timer_stop(app->timer);
    furi_timer_free(app->timer);
    if(app->tx) gate_debruijn_tx_free(app->tx);

    view_dispatcher_remove_view(app->vd, ViewConfig);
    view_dispatcher_remove_view(app->vd, ViewTx);
    variable_item_list_free(app->config);
    view_free(app->tx_view);
    view_dispatcher_free(app->vd);

    furi_record_close(RECORD_NOTIFICATION);
    furi_record_close(RECORD_GUI);
    free(app);
}

int32_t gate_debruijn_app(void* p) {
    UNUSED(p);
    App* app = app_alloc();
    view_dispatcher_attach_to_gui(app->vd, app->gui, ViewDispatcherTypeFullscreen);
    view_dispatcher_switch_to_view(app->vd, ViewConfig);
    view_dispatcher_run(app->vd);
    app_free(app);
    return 0;
}
