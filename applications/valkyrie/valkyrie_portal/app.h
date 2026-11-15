#pragma once

#include <furi.h>
#include <furi_hal_serial_types.h>
#include <gui/gui.h>
#include <gui/view.h>
#include <gui/view_dispatcher.h>
#include <gui/modules/submenu.h>
#include <gui/modules/text_input.h>

#include "esp_at.h"
#include "qrcodegen.h"

#define VALKYRIE_QR_MAX_VERSION 10
#define VALKYRIE_QR_BUFFER_LEN qrcodegen_BUFFER_LEN_FOR_VERSION(VALKYRIE_QR_MAX_VERSION)

#define VALKYRIE_WIFI_SSID_MAX 33

#define VALKYRIE_PORTAL_HTML_TRANSFER_MAX 1024

typedef enum {
    ValkyrieCommanderViewMenu,
    ValkyrieCommanderViewMessage,
    ValkyrieCommanderViewTerminal,
    ValkyrieCommanderViewTextInput,
    ValkyrieCommanderViewConnectSettings,
    ValkyrieCommanderViewValkyriePortalQr,
} ValkyrieCommanderView;

typedef enum {
    MenuContextValkyriePortal,
} MenuContext;

typedef enum {
    TextInputPurposeNone,
    TextInputPurposeValkyriePortalSsid,
} TextInputPurpose;

#define VALKYRIE_TEXT_INPUT_BUFFER_MAX 192

typedef struct {
    Gui* gui;
    ViewDispatcher* view_dispatcher;

    Submenu* submenu;
    TextInput* text_input;

    EspAt* esp_at;
    size_t pin_option_index;
    size_t baud_option_index;

    bool esp32_detected;
    ValkyrieCommanderView current_view;

    bool message_view_detecting;
    bool     message_view_not_detected_focus_left;
    bool     message_view_serial_busy;
    bool     message_view_serial_retrying;
    bool     message_view_serial_retry_failed;
    bool     message_view_attacks_disabled;
    bool     message_view_wifi_disconnect_required;
    uint8_t  serial_busy_countdown;
    FuriTimer* serial_busy_timer;
    FuriTimer* serial_retry_timer;
    FuriTimer* portal_sync_timer;
    View* message_view;

    MenuContext menu_context;
    MenuContext menu_return_context;

    FuriString* log;
    View* terminal_view;
    size_t terminal_scroll;
    size_t terminal_max_scroll;

    bool showing_results;
    FuriString* results_text;

    TextInputPurpose text_input_purpose;
    char text_input_buffer[VALKYRIE_TEXT_INPUT_BUFFER_MAX];

    View* connect_settings_view;
    uint8_t connect_settings_selected;

    FuriString* portal_ssid;
    View* valkyrieportal_qr_view;
    uint8_t qr_buf[VALKYRIE_QR_BUFFER_LEN];
    int qr_size;
    bool portal_running;
} App;

void app_log(App* app, const char* fmt, ...);
void app_render_log(App* app);
bool app_expect_line(App* app, const char* expected, uint32_t timeout_ms);
void app_switch_to_menu(App* app, MenuContext ctx);

void app_show_text_input(App* app, const char* header, TextInputPurpose purpose, const char* prefill);

void app_menu_item_callback(void* context, uint32_t index);

size_t app_pin_option_count(void);
const char* app_pin_option_label(size_t index);
size_t app_baud_option_count(void);
uint32_t app_baud_option_value(size_t index);

bool app_probe_uart_selected(App* app);
void app_retry_detection(App* app);
void app_recheck_attacks_enabled(App* app);
