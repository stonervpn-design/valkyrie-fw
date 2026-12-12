#include <furi.h>
#include <furi_hal.h>
#include <gui/gui.h>
#include <gui/elements.h>
#include <gui/view.h>
#include <gui/view_dispatcher.h>
#include <gui/modules/text_input.h>
#include <input/input.h>
#include <storage/storage.h>
#include <namechanger/namechanger.h>
#include <flipper_format/flipper_format.h>
#include <assets_icons.h>
#include "valkyrie_setup_icons.h"

#define VALKYRIE_PIN_LENGTH_OFFSET  45
#define VALKYRIE_SETTINGS_XOR_KEY   0xAD
#define VALKYRIE_SETTINGS_INT_PATH  "/int/Valkyrie.data"

static bool valkyrie_setup_pin_is_set(void) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    File* f = storage_file_alloc(storage);
    bool has_pin = false;
    if(storage_file_open(f, VALKYRIE_SETTINGS_INT_PATH, FSAM_READ, FSOM_OPEN_EXISTING)) {
        uint8_t buf[VALKYRIE_PIN_LENGTH_OFFSET + 1];
        if(storage_file_read(f, buf, sizeof(buf)) == sizeof(buf)) {
            uint8_t pin_len = buf[VALKYRIE_PIN_LENGTH_OFFSET] ^ VALKYRIE_SETTINGS_XOR_KEY;
            has_pin = (pin_len > 0);
        }
        storage_file_close(f);
    }
    storage_file_free(f);
    furi_record_close(RECORD_STORAGE);
    return has_pin;
}

#define PIN_MIN_LEN 1
#define PIN_MAX_LEN 10

#define VALKYRIE_SETUP_FLAG_DIR          "/ext/apps_data/valkyrie_setup"
#define VALKYRIE_SETUP_FLAG_PATH         "/ext/apps_data/valkyrie_setup/completed.flag"
#define VALKYRIE_SETUP_DONE_INT_PATH     "/int/valkyrie_setup.done"
#define VALKYRIE_SETUP_PENDING_PIN_PATH  "/ext/apps_data/valkyrie_setup/valkyrie_pend.tmp"
#define VALKYRIE_SETUP_AUTO_ARG          "auto"
#define VALKYRIE_SETUP_WIPER_ARG         "wiper"

typedef enum {
    Page1_Welcome = 1,
    Page2_RenamePrompt,
    Page3_RenameAction,
    Page4_PinPrompt,
    Page5_PinAction,
    Page6_Complete,
} ValkyrieSetupPage;

static ValkyrieSetupPage valkyrie_post_rename_page(void) {
    return valkyrie_setup_pin_is_set() ? Page6_Complete : Page4_PinPrompt;
}

typedef struct {
    char    first[PIN_MAX_LEN + 1];
    uint8_t first_len;
    char    confirm[PIN_MAX_LEN + 1];
    uint8_t confirm_len;
    uint8_t selected_row;
    uint8_t selected_col;
    bool    confirming;
    bool    mismatch;
} PinState;

typedef struct {
    ValkyrieSetupPage current_page;
    bool         completed;
    bool         name_changed;
    bool         pin_changed;
    bool         wiper_launch;
    char         device_name[FURI_HAL_VERSION_ARRAY_NAME_LENGTH];
    PinState     pin;
    uint32_t     ignore_input_until;

} ValkyrieSetupModel;

typedef enum {
    ViewIdMain      = 0,
    ViewIdTextInput = 1,
} ValkyrieSetupViewId;

typedef enum {
    EventRenameOk      = 0,
    EventRenameBack    = 1,
    EventSetupComplete = 2,
} ValkyrieSetupEvent;

typedef struct {
    ViewDispatcher* view_dispatcher;
    View*           main_view;
    TextInput*      text_input;
    ValkyrieSetupModel*  model;
    FuriMutex*      mutex;
    FuriTimer*      complete_timer;
    bool            complete_armed;
} ValkyrieSetupApp;

static bool valkyrie_setup_already_ran(void) {

    Storage* storage = furi_record_open(RECORD_STORAGE);
    bool ext_done = storage_file_exists(storage, VALKYRIE_SETUP_FLAG_PATH);
    bool int_done = storage_file_exists(storage, VALKYRIE_SETUP_DONE_INT_PATH);
    furi_record_close(RECORD_STORAGE);
    return ext_done || int_done;
}

static void valkyrie_setup_write_flag(void) {

    Storage* storage = furi_record_open(RECORD_STORAGE);
    storage_simply_mkdir(storage, VALKYRIE_SETUP_FLAG_DIR);

    File* f = storage_file_alloc(storage);
    if(storage_file_open(f, VALKYRIE_SETUP_FLAG_PATH, FSAM_WRITE, FSOM_CREATE_ALWAYS)) {
        storage_file_write(f, "1", 1);
        storage_file_close(f);
    }
    storage_file_free(f);

    f = storage_file_alloc(storage);
    if(storage_file_open(f, VALKYRIE_SETUP_DONE_INT_PATH, FSAM_WRITE, FSOM_CREATE_ALWAYS)) {
        storage_file_write(f, "1", 1);
        storage_file_close(f);
    }
    storage_file_free(f);

    furi_record_close(RECORD_STORAGE);
}

static void valkyrie_setup_write_pending_pin(const char* pin_data, uint8_t pin_len) {
    static const uint8_t k1[10] = {0, 0, 0, 0, 1, 1, 1, 1, 2, 2};
    static const uint8_t k2[10] = {0, 1, 2, 3, 0, 1, 2, 3, 0, 1};

    char encoded[PIN_MAX_LEN * 2];
    uint8_t enc_len = 0;
    for(uint8_t i = 0; i < pin_len && enc_len + 2 <= (uint8_t)sizeof(encoded); i++) {
        uint8_t d = (uint8_t)(pin_data[i] - '0') % 10;
        encoded[enc_len++] = (char)k1[d];
        encoded[enc_len++] = (char)k2[d];
    }

    Storage* storage = furi_record_open(RECORD_STORAGE);
    storage_simply_mkdir(storage, VALKYRIE_SETUP_FLAG_DIR);
    File* f = storage_file_alloc(storage);
    if(storage_file_open(f, VALKYRIE_SETUP_PENDING_PIN_PATH, FSAM_WRITE, FSOM_CREATE_ALWAYS)) {
        storage_file_write(f, &enc_len, sizeof(uint8_t));
        storage_file_write(f, encoded, enc_len);
        storage_file_close(f);
    }
    storage_file_free(f);
    furi_record_close(RECORD_STORAGE);
}

#define PIN_GRID_ROWS 3
#define PIN_GRID_COLS 4
#define PIN_KEY_WIDTH 25
#define PIN_KEY_HEIGHT 11
#define PIN_GRID_START_X 5
#define PIN_GRID_START_Y 24
#define PIN_X_GAP 2
#define PIN_Y_GAP 1
#define PIN_SIDEBAR_GAP_X 12

static const char* const pin_digit_text[9] = {
    "1", "2", "3",
    "4", "5", "6",
    "7", "8", "9"
};

static void valkyrie_setup_draw_pin(Canvas* canvas, ValkyrieSetupModel* model) {
    PinState* p = &model->pin;

    canvas_set_font(canvas, FontPrimary);
    if(p->mismatch) {
        canvas_draw_str_aligned(canvas, 64, 4, AlignCenter, AlignTop, "PIN Mismatch!");
    } else if(!p->confirming) {
        canvas_draw_str_aligned(canvas, 64, 4, AlignCenter, AlignTop, "Set PIN:");
    } else {
        canvas_draw_str_aligned(canvas, 64, 4, AlignCenter, AlignTop, "Confirm PIN:");
    }

    uint8_t cur_len = p->confirming ? p->confirm_len : p->first_len;

    if(cur_len > 0) {
        uint8_t dot_gap = (cur_len > 6) ? 5 : 7;
        int16_t dot_width = (int16_t)((cur_len * dot_gap) - 1);
        int16_t dot_start = 64 - (dot_width / 2);
        for(uint8_t i = 0; i < cur_len; i++) {
            canvas_draw_disc(canvas, dot_start + (i * dot_gap), 16, 2);
        }
    }

    for(uint8_t row = 0; row < PIN_GRID_ROWS; row++) {
        for(uint8_t col = 0; col < PIN_GRID_COLS; col++) {
            int16_t box_x = PIN_GRID_START_X + (col * (PIN_KEY_WIDTH + PIN_X_GAP));
            if(col == 3) box_x += PIN_SIDEBAR_GAP_X;
            int16_t box_y = PIN_GRID_START_Y + (row * (PIN_KEY_HEIGHT + PIN_Y_GAP));

            bool is_selected = (row == p->selected_row && col == p->selected_col);
            if(is_selected) {
                canvas_set_color(canvas, ColorBlack);
                canvas_draw_rbox(canvas, box_x, box_y, PIN_KEY_WIDTH, PIN_KEY_HEIGHT, 2);
                canvas_set_color(canvas, ColorWhite);
            } else {
                canvas_set_color(canvas, ColorBlack);
                canvas_draw_rframe(canvas, box_x, box_y, PIN_KEY_WIDTH, PIN_KEY_HEIGHT, 2);
            }

            if(col < 3) {
                uint8_t idx = (row * 3) + col;
                canvas_set_font(canvas, FontPrimary);
                canvas_draw_str_aligned(
                    canvas,
                    box_x + (PIN_KEY_WIDTH / 2),
                    box_y + (PIN_KEY_HEIGHT / 2) + 1,
                    AlignCenter, AlignCenter, pin_digit_text[idx]);
            } else {
                int16_t text_x = box_x + (PIN_KEY_WIDTH / 2);
                int16_t text_y = box_y + (PIN_KEY_HEIGHT / 2) + 1;

                if(row == 0) {

                    int16_t x = box_x + 6;
                    int16_t y = box_y + 1;
                    canvas_draw_line(canvas, x, y + 4, x + 4, y);
                    canvas_draw_line(canvas, x, y + 4, x + 4, y + 8);
                    canvas_draw_line(canvas, x + 4, y, x + 12, y);
                    canvas_draw_line(canvas, x + 4, y + 8, x + 12, y + 8);
                    canvas_draw_line(canvas, x + 12, y, x + 12, y + 8);
                    canvas_draw_line(canvas, x + 6, y + 2, x + 10, y + 6);
                    canvas_draw_line(canvas, x + 10, y + 2, x + 6, y + 6);
                } else if(row == 1) {
                    canvas_set_font(canvas, FontPrimary);
                    canvas_draw_str_aligned(canvas, text_x, text_y, AlignCenter, AlignCenter, "0");
                } else {
                    canvas_set_font(canvas, FontKeyboard);
                    canvas_draw_str_aligned(canvas, text_x, text_y, AlignCenter, AlignCenter, "OK");
                }
            }
            canvas_set_color(canvas, ColorBlack);
        }
    }
}

static void valkyrie_setup_draw_main(Canvas* canvas, void* ctx) {

    ValkyrieSetupApp* app = *(ValkyrieSetupApp**)ctx;
    furi_mutex_acquire(app->mutex, FuriWaitForever);
    ValkyrieSetupModel* model = app->model;

    canvas_clear(canvas);
    canvas_set_color(canvas, ColorBlack);

    switch(model->current_page) {
        case Page1_Welcome:
            canvas_draw_icon(canvas, 0, 0, &I_valkyrie_64x64);
            canvas_set_font(canvas, FontPrimary);
            elements_multiline_text_aligned(
                canvas, 96, 28, AlignCenter, AlignCenter, "Welcome\nto\nValkyrie v2.1");
            elements_button_right(canvas, "Next");
            break;

        case Page2_RenamePrompt: {
            canvas_set_font(canvas, FontPrimary);
            char greet[48];
            snprintf(
                greet, sizeof(greet), "Hi, %s!",
                furi_hal_version_get_name_ptr() ? furi_hal_version_get_name_ptr() : "Flipper");
            canvas_draw_str_aligned(canvas, 64, 14, AlignCenter, AlignCenter, greet);
            canvas_set_font(canvas, FontSecondary);
            elements_multiline_text_aligned(
                canvas, 64, 36, AlignCenter, AlignCenter,
                "Want to rename\nyour Flipper?");
            elements_button_left(canvas, "Skip");
            elements_button_right(canvas, "Rename");
            break;
        }

        case Page3_RenameAction:
            canvas_set_font(canvas, FontSecondary);
            canvas_draw_str_aligned(canvas, 64, 32, AlignCenter, AlignCenter, "Loading...");
            break;

        case Page4_PinPrompt:
            canvas_set_font(canvas, FontPrimary);
            canvas_draw_str_aligned(canvas, 64, 15, AlignCenter, AlignCenter, "PIN SECURITY");
            canvas_set_font(canvas, FontSecondary);
            elements_multiline_text_aligned(
                canvas, 64, 38, AlignCenter, AlignCenter,
                "Protect your flipper with\na PIN? (RECOMMENDED!)");
            elements_button_left(canvas, "Skip");
            elements_button_right(canvas, "Next");
            break;

        case Page5_PinAction:
            valkyrie_setup_draw_pin(canvas, model);
            break;

        case Page6_Complete: {
            canvas_set_font(canvas, FontPrimary);
            const char* done_nm =
                model->name_changed ? model->device_name : furi_hal_version_get_name_ptr();
            if(!done_nm) done_nm = "Flipper";
            char done_msg[64];
            if(model->pin_changed && !model->name_changed) {
                snprintf(done_msg, sizeof(done_msg), "PIN Set!");
            } else if(model->name_changed && model->pin_changed) {
                snprintf(done_msg, sizeof(done_msg), "Welcome %s!\nPIN Set!", done_nm);
            } else {
                snprintf(done_msg, sizeof(done_msg), "Welcome %s!", done_nm);
            }
            elements_multiline_text_aligned(canvas, 64, 32, AlignCenter, AlignCenter, done_msg);
            if(!app->complete_armed) {
                app->complete_armed = true;
                furi_timer_start(app->complete_timer, furi_ms_to_ticks(2000));
            }
            break;
        }
    }

    furi_mutex_release(app->mutex);
}

static void valkyrie_setup_text_input_done(void* ctx) {
    ValkyrieSetupApp* app = ctx;
    view_dispatcher_send_custom_event(app->view_dispatcher, EventRenameOk);
}

static bool valkyrie_setup_input_main(InputEvent* event, void* ctx) {
    ValkyrieSetupApp* app = ctx;
    if(event->type != InputTypeShort && event->type != InputTypeRepeat) return false;

    furi_mutex_acquire(app->mutex, FuriWaitForever);
    ValkyrieSetupModel* model = app->model;

    if(model->ignore_input_until && furi_get_tick() < model->ignore_input_until) {
        furi_mutex_release(app->mutex);
        return true;
    }
    model->ignore_input_until = 0;

    InputKey key = event->key;
    bool consumed = true;

    switch(model->current_page) {
        case Page1_Welcome:
            if(key == InputKeyBack) {
                model->current_page = Page6_Complete;
            } else if(key == InputKeyOk || key == InputKeyRight) {
                model->current_page = Page2_RenamePrompt;
            }
            break;

        case Page2_RenamePrompt:
            if(key == InputKeyBack) {
                model->current_page = Page1_Welcome;
            } else if(key == InputKeyLeft) {
                model->current_page = valkyrie_post_rename_page();
            } else if(key == InputKeyOk || key == InputKeyRight) {
                model->current_page = Page3_RenameAction;
                const char* cur = furi_hal_version_get_name_ptr();
                strlcpy(model->device_name, cur ? cur : "", sizeof(model->device_name));

                furi_mutex_release(app->mutex);

                text_input_reset(app->text_input);
                text_input_set_header_text(app->text_input, "Flipper Name:");
                text_input_set_result_callback(
                    app->text_input,
                    valkyrie_setup_text_input_done,
                    app,
                    model->device_name,
                    FURI_HAL_VERSION_ARRAY_NAME_LENGTH,
                    true);
                view_dispatcher_switch_to_view(app->view_dispatcher, ViewIdTextInput);
                return true;
            }
            break;

        case Page3_RenameAction:
            break;

        case Page4_PinPrompt:
            if(key == InputKeyBack) {

                model->current_page = Page2_RenamePrompt;
            } else if(key == InputKeyLeft) {

                model->current_page = Page6_Complete;
            } else if(key == InputKeyOk || key == InputKeyRight) {
                PinState* p = &model->pin;
                memset(p, 0, sizeof(PinState));
                model->current_page = Page5_PinAction;
            }
            break;

        case Page5_PinAction: {
            PinState* p = &model->pin;
            uint8_t* cur_len = p->confirming ? &p->confirm_len : &p->first_len;
            char*    cur_buf = p->confirming ? p->confirm   : p->first;

            if(p->mismatch) {
                p->mismatch = false;
                p->confirming = false;
                p->first_len = 0;
                p->confirm_len = 0;
                p->selected_row = 0;
                p->selected_col = 0;
                memset(p->first, 0, sizeof(p->first));
                memset(p->confirm, 0, sizeof(p->confirm));
                break;
            }

            if(key == InputKeyUp) {
                p->selected_row = (p->selected_row + PIN_GRID_ROWS - 1) % PIN_GRID_ROWS;
            } else if(key == InputKeyDown) {
                p->selected_row = (p->selected_row + 1) % PIN_GRID_ROWS;
            } else if(key == InputKeyLeft) {
                p->selected_col = (p->selected_col + PIN_GRID_COLS - 1) % PIN_GRID_COLS;
            } else if(key == InputKeyRight) {
                p->selected_col = (p->selected_col + 1) % PIN_GRID_COLS;
            } else if(key == InputKeyOk) {
                if(p->selected_col < 3) {

                    uint8_t idx = (p->selected_row * 3) + p->selected_col;
                    if(*cur_len < PIN_MAX_LEN) {
                        cur_buf[*cur_len] = (char)('1' + idx);
                        (*cur_len)++;
                        cur_buf[*cur_len] = 0;
                    }
                } else if(p->selected_row == 0) {

                    if(*cur_len > 0) {
                        (*cur_len)--;
                        cur_buf[*cur_len] = 0;
                    } else if(p->confirming) {
                        p->confirming = false;
                        p->confirm_len = 0;
                        memset(p->confirm, 0, sizeof(p->confirm));
                    } else {
                        model->current_page = Page4_PinPrompt;
                    }
                } else if(p->selected_row == 1) {

                    if(*cur_len < PIN_MAX_LEN) {
                        cur_buf[*cur_len] = '0';
                        (*cur_len)++;
                        cur_buf[*cur_len] = 0;
                    }
                } else {

                    if(*cur_len >= PIN_MIN_LEN) {
                        if(!p->confirming) {
                            p->confirming = true;
                            p->selected_row = 0;
                            p->selected_col = 0;
                        } else {
                            if(p->first_len == p->confirm_len &&
                               memcmp(p->first, p->confirm, p->first_len) == 0) {
                                valkyrie_setup_write_pending_pin(p->first, p->first_len);
                                model->pin_changed = true;
                                model->current_page = Page6_Complete;
                            } else {
                                p->mismatch = true;
                            }
                        }
                    }
                }
            } else if(key == InputKeyBack) {

                if(*cur_len > 0) {
                    (*cur_len)--;
                    cur_buf[*cur_len] = 0;
                } else if(p->confirming) {
                    p->confirming = false;
                    p->confirm_len = 0;
                    memset(p->confirm, 0, sizeof(p->confirm));
                } else {
                    model->current_page = Page4_PinPrompt;
                }
            }
            break;
        }

        case Page6_Complete:
            if(key == InputKeyBack || key == InputKeyOk || key == InputKeyRight) {
                model->completed = true;
                furi_mutex_release(app->mutex);
                view_dispatcher_stop(app->view_dispatcher);
                return true;
            }
            break;

        default:
            consumed = false;
            break;
    }

    furi_mutex_release(app->mutex);

    view_dispatcher_switch_to_view(app->view_dispatcher, ViewIdMain);
    return consumed;
}

static void valkyrie_setup_complete_timer_cb(void* ctx) {
    ValkyrieSetupApp* app = ctx;
    view_dispatcher_send_custom_event(app->view_dispatcher, EventSetupComplete);
}

static bool valkyrie_setup_custom_event(void* ctx, uint32_t event) {
    ValkyrieSetupApp* app = ctx;

    if(event == EventSetupComplete) {
        furi_mutex_acquire(app->mutex, FuriWaitForever);
        app->model->completed = true;
        furi_mutex_release(app->mutex);
        view_dispatcher_stop(app->view_dispatcher);
        return true;
    }

    if(event == EventRenameOk) {

        char name_copy[FURI_HAL_VERSION_ARRAY_NAME_LENGTH];
        furi_mutex_acquire(app->mutex, FuriWaitForever);
        strlcpy(name_copy, app->model->device_name, sizeof(name_copy));
        furi_mutex_release(app->mutex);

        if(strlen(name_copy) > 0) {
            Storage* st = (Storage*)furi_record_open(RECORD_STORAGE);
            storage_simply_mkdir(st, EXT_PATH("System"));
            FlipperFormat* nf = flipper_format_file_alloc(st);
            if(flipper_format_file_open_always(nf, NAMECHANGER_PATH) &&
               flipper_format_write_header_cstr(nf, NAMECHANGER_HEADER, NAMECHANGER_VERSION) &&
               flipper_format_write_string_cstr(nf, "Name", name_copy)) {
                furi_mutex_acquire(app->mutex, FuriWaitForever);
                app->model->name_changed = true;
                furi_mutex_release(app->mutex);
                furi_hal_version_set_name(name_copy);
            }
            flipper_format_file_close(nf);
            flipper_format_free(nf);
            furi_record_close(RECORD_STORAGE);
        }

        furi_mutex_acquire(app->mutex, FuriWaitForever);
        app->model->current_page = valkyrie_post_rename_page();
        furi_mutex_release(app->mutex);
        view_dispatcher_switch_to_view(app->view_dispatcher, ViewIdMain);
    }
    return true;
}

static bool valkyrie_setup_nav_event(void* ctx) {
    ValkyrieSetupApp* app = ctx;
    furi_mutex_acquire(app->mutex, FuriWaitForever);
    if(app->model->current_page != Page6_Complete) {
        app->model->current_page = Page2_RenamePrompt;
    }
    furi_mutex_release(app->mutex);
    view_dispatcher_switch_to_view(app->view_dispatcher, ViewIdMain);
    return true;
}

int32_t valkyrie_setup_app(void* p) {
    bool auto_launch  = (p != NULL) && (strcmp((const char*)p, VALKYRIE_SETUP_AUTO_ARG)  == 0);
    bool wiper_launch = (p != NULL) && (strcmp((const char*)p, VALKYRIE_SETUP_WIPER_ARG) == 0);

    if(auto_launch && valkyrie_setup_already_ran()) return 0;

    ValkyrieSetupApp* app = malloc(sizeof(ValkyrieSetupApp));
    app->model = malloc(sizeof(ValkyrieSetupModel));
    memset(app->model, 0, sizeof(ValkyrieSetupModel));
    app->model->current_page = Page1_Welcome;
    app->model->wiper_launch = wiper_launch;
    if(auto_launch) {

        app->model->ignore_input_until = furi_get_tick() + furi_ms_to_ticks(600);
    }
    app->mutex = furi_mutex_alloc(FuriMutexTypeNormal);
    app->complete_timer = furi_timer_alloc(valkyrie_setup_complete_timer_cb, FuriTimerTypeOnce, app);
    app->complete_armed = false;

    app->view_dispatcher = view_dispatcher_alloc();
    Gui* gui = furi_record_open(RECORD_GUI);
    view_dispatcher_attach_to_gui(app->view_dispatcher, gui, ViewDispatcherTypeFullscreen);
    view_dispatcher_set_event_callback_context(app->view_dispatcher, app);
    view_dispatcher_set_custom_event_callback(app->view_dispatcher, valkyrie_setup_custom_event);
    view_dispatcher_set_navigation_event_callback(app->view_dispatcher, valkyrie_setup_nav_event);

    app->main_view = view_alloc();
    view_set_context(app->main_view, app);
    view_set_draw_callback(app->main_view, valkyrie_setup_draw_main);
    view_set_input_callback(app->main_view, valkyrie_setup_input_main);

    view_allocate_model(app->main_view, ViewModelTypeLockFree, sizeof(ValkyrieSetupApp*));
    ValkyrieSetupApp** model_slot = (ValkyrieSetupApp**)view_get_model(app->main_view);
    *model_slot = app;
    view_commit_model(app->main_view, false);

    view_dispatcher_add_view(app->view_dispatcher, ViewIdMain, app->main_view);

    app->text_input = text_input_alloc();
    view_dispatcher_add_view(
        app->view_dispatcher, ViewIdTextInput, text_input_get_view(app->text_input));

    view_dispatcher_switch_to_view(app->view_dispatcher, ViewIdMain);
    view_dispatcher_run(app->view_dispatcher);

    bool write_flag = !wiper_launch;
    /* Capture whether a PIN was set before the model is freed. When setup
     * completes WITHOUT a PIN, the PIN path never wrote the pending marker,
     * so Valkyrie.data would never be created and the desktop integrity check
     * would reset-loop. Drop a length-0 finalize marker so the desktop creates
     * a valid no-PIN Valkyrie.data on its next integrity tick. */
    bool pin_set = app->model->pin_changed;

    view_dispatcher_remove_view(app->view_dispatcher, ViewIdMain);
    view_dispatcher_remove_view(app->view_dispatcher, ViewIdTextInput);
    view_free(app->main_view);
    text_input_free(app->text_input);
    view_dispatcher_free(app->view_dispatcher);
    furi_record_close(RECORD_GUI);
    furi_timer_stop(app->complete_timer);
    furi_timer_free(app->complete_timer);
    furi_mutex_free(app->mutex);
    free(app->model);
    free(app);

    if(write_flag) {
        if(!pin_set) valkyrie_setup_write_pending_pin("", 0);
        valkyrie_setup_write_flag();
    }

    return 0;
}
