#pragma once

#include <furi.h>
#include <furi_hal_serial_types.h>
#include <gui/gui.h>
#include <gui/view.h>
#include <gui/view_dispatcher.h>
#include <gui/modules/submenu.h>
#include <gui/modules/text_input.h>

#include "esp_at.h"

typedef enum {
    ValkyrieDownloaderViewMenu,
    ValkyrieDownloaderViewMessage,
    ValkyrieDownloaderViewTerminal,
    ValkyrieDownloaderViewNetworkList,
    ValkyrieDownloaderViewTextInput,
    ValkyrieDownloaderViewStationList,
    ValkyrieDownloaderViewConnectSettings,
    ValkyrieDownloaderViewSavedWifiList,
    ValkyrieDownloaderViewDownloadFound,
    ValkyrieDownloaderViewDownloadProgress,
    ValkyrieDownloaderViewDownloadSettings,
    ValkyrieDownloaderViewDownloadResume,
    ValkyrieDownloaderViewCatalogAppList,
    ValkyrieDownloaderViewMyAppsList,
    ValkyrieDownloaderViewGithubFileList,
    ValkyrieDownloaderViewCatalogDisclaimer,
} ValkyrieDownloaderView;

typedef enum {
    MenuContextMain,
    MenuContextWifi,
    MenuContextWifiConnection,
    MenuContextWifiRecon,
    MenuContextWifiAttacks,
    MenuContextWifiSavedAction,
    MenuContextCatalog,
} MenuContext;

typedef enum {
    MenuMainWifi,
    MenuMainCatalog,
    MenuMainMyApps,
    MenuMainGithub,
    MenuMainFileDownloader,
    MenuMainSettings,
    MenuMainTerminal,
    MenuMainTerminalCommand,
} MenuMainIndex;

typedef enum {
    TextInputPurposeNone,
    TextInputPurposePassword,
    TextInputPurposeBeaconSsids,
    TextInputPurposeTerminalCommand,
    TextInputPurposeSavedWifiEditPassword,
    TextInputPurposeHttpDownloadUrl,
    TextInputPurposeGithubRepo,
} TextInputPurpose;

#define VALKYRIE_WIFI_NETWORK_MAX 24
#define VALKYRIE_WIFI_SSID_MAX    33

typedef struct {
    char ssid[VALKYRIE_WIFI_SSID_MAX];
    int rssi;
    bool secure;
    bool saved;
    int scan_index;
} ValkyrieWifiNetwork;

#define VALKYRIE_SAVED_WIFI_MAX 8
#define VALKYRIE_WIFI_PASS_MAX  64

typedef struct {
    char ssid[VALKYRIE_WIFI_SSID_MAX];
    char password[VALKYRIE_WIFI_PASS_MAX];
} ValkyrieSavedWifi;

#define VALKYRIE_STATION_MAX     16
#define VALKYRIE_STATION_MAC_MAX 18

typedef struct {
    char mac[VALKYRIE_STATION_MAC_MAX];
    int rssi;
} ValkyrieStation;

#define VALKYRIE_TEXT_INPUT_BUFFER_MAX 320

#define VALKYRIE_DOWNLOAD_DIR      "/ext/downloads"
#define VALKYRIE_DOWNLOAD_DATA_DIR "/ext/apps_data/valkyrie_file_downloader"
#define VALKYRIE_DOWNLOAD_BAUD     115200U
#define VALKYRIE_DOWNLOAD_NAME_MAX 64
#define VALKYRIE_DOWNLOAD_TYPE_MAX 48
#define VALKYRIE_DOWNLOAD_ERR_MAX  64
#define VALKYRIE_DOWNLOAD_PATH_MAX 160

#define VALKYRIE_DOWNLOAD_CONNECT_TIMEOUT_MS 28000

#define VALKYRIE_APPS_DIR "/ext/apps"

typedef struct {
    uint32_t baud;
    uint8_t retry_attempts;
    uint16_t timeout_sec;
    bool auto_lower_baud;
} DownloaderSettings;

typedef enum {

    DownloadPurposeFile,
    DownloadPurposeCatalogPage,
    DownloadPurposeCatalogInstall,
    DownloadPurposeGithubRepoInfo,
    DownloadPurposeGithubTree,
    DownloadPurposeGithubFile,
} DownloadPurpose;

typedef enum {
    CatalogCategoryBluetooth,
    CatalogCategoryGames,
    CatalogCategoryGPIO,
    CatalogCategoryInfrared,
    CatalogCategoryIButton,
    CatalogCategoryMedia,
    CatalogCategoryNFC,
    CatalogCategoryRFID,
    CatalogCategorySubGHz,
    CatalogCategoryTools,
    CatalogCategoryUSB,
    CatalogCategoryCount,
} CatalogCategory;

#define VALKYRIE_CATALOG_APP_MAX  25
#define VALKYRIE_CATALOG_NAME_MAX 40
#define VALKYRIE_CATALOG_DESC_MAX 96
#define VALKYRIE_CATALOG_ID_MAX   32
#define VALKYRIE_CATALOG_VER_MAX  16

typedef struct {
    char alias[VALKYRIE_CATALOG_ID_MAX];
    char name[VALKYRIE_CATALOG_NAME_MAX];
    char description[VALKYRIE_CATALOG_DESC_MAX];
    char version[VALKYRIE_CATALOG_VER_MAX];
    char build_id[VALKYRIE_CATALOG_ID_MAX];
} CatalogAppEntry;

#define VALKYRIE_MYAPPS_MAX      64
#define VALKYRIE_MYAPPS_PATH_MAX 160
#define VALKYRIE_MYAPPS_LABEL_MAX 48

typedef struct {
    char path[VALKYRIE_MYAPPS_PATH_MAX];
    char label[VALKYRIE_MYAPPS_LABEL_MAX];
} MyAppEntry;

#define VALKYRIE_GITHUB_FILE_MAX  32
#define VALKYRIE_GITHUB_PATH_MAX  160
#define VALKYRIE_GITHUB_OWNER_MAX 40
#define VALKYRIE_GITHUB_REPO_MAX  60

typedef struct {
    char path[VALKYRIE_GITHUB_PATH_MAX];
} GithubFileEntry;

typedef struct {
    Gui* gui;
    ViewDispatcher* view_dispatcher;

    Submenu* submenu;
    TextInput* text_input;

    EspAt* esp_at;
    size_t pin_option_index;
    size_t baud_option_index;

    bool esp32_detected;
    bool launch_wifi_connection;
    ValkyrieDownloaderView current_view;

    bool message_view_detecting;
    bool     message_view_not_detected_focus_left;
    bool     message_view_serial_busy;
    bool     message_view_serial_retrying;
    bool     message_view_serial_retry_failed;
    bool     message_view_portal_running;
    uint8_t  serial_busy_countdown;
    FuriTimer* serial_busy_timer;
    FuriTimer* serial_retry_timer;
    View* message_view;

    MenuContext menu_context;
    MenuContext menu_return_context;

    bool wifi_menu_connected;
    uint32_t main_menu_selected;

    FuriString* log;
    View* terminal_view;
    size_t terminal_scroll;

    View* network_list_view;
    ValkyrieWifiNetwork networks[VALKYRIE_WIFI_NETWORK_MAX];
    size_t network_count;
    size_t network_selected;
    size_t network_scroll;
    bool network_list_for_connect;
    FuriString* pending_ssid;

    View* station_list_view;
    ValkyrieStation stations[VALKYRIE_STATION_MAX];
    size_t station_count;
    size_t station_selected;
    size_t station_scroll;
    bool has_target_station;
    char target_station_mac[VALKYRIE_STATION_MAC_MAX];

    TextInputPurpose text_input_purpose;
    char text_input_buffer[VALKYRIE_TEXT_INPUT_BUFFER_MAX];

    bool expert_mode;

    View* connect_settings_view;
    uint8_t connect_settings_selected;

    View* saved_wifi_list_view;
    ValkyrieSavedWifi saved_wifi[VALKYRIE_SAVED_WIFI_MAX];
    size_t saved_wifi_count;
    size_t saved_wifi_selected;
    size_t saved_wifi_scroll;

    DownloaderSettings download_settings;
    uint8_t download_settings_selected;
    View* download_settings_view;

    DownloadPurpose download_purpose;
    ValkyrieDownloaderView download_return_view;

    bool download_confirmed;
    volatile bool download_connected;
    volatile uint32_t download_connect_attempt_tick;

    char download_url[VALKYRIE_TEXT_INPUT_BUFFER_MAX];
    char download_found_name[VALKYRIE_DOWNLOAD_NAME_MAX];
    char download_found_type[VALKYRIE_DOWNLOAD_TYPE_MAX];
    uint32_t download_found_size;
    bool download_found_type_suspicious;
    bool download_found_focus_left;
    View* download_found_view;

    View* download_progress_view;
    FuriTimer* download_progress_timer;
    FuriThread* download_worker;
    volatile bool download_worker_running;
    volatile bool download_cancel_requested;

    volatile uint32_t download_cancel_requested_tick;
    FuriMutex* download_progress_mutex;
    volatile uint32_t download_progress_bytes;
    volatile uint32_t download_progress_total;

    volatile uint8_t download_progress_attempt;
    volatile uint8_t download_progress_max_attempts;
    volatile bool download_progress_done;
    volatile bool download_progress_ok;
    char download_progress_error[VALKYRIE_DOWNLOAD_ERR_MAX];
    char download_path[VALKYRIE_DOWNLOAD_PATH_MAX];

    char download_resume_url[VALKYRIE_TEXT_INPUT_BUFFER_MAX];
    char download_resume_name[VALKYRIE_DOWNLOAD_NAME_MAX];
    char download_resume_path[VALKYRIE_DOWNLOAD_PATH_MAX];
    bool download_resume_focus_left;
    View* download_resume_view;

    bool catalog_disclaimer_shown;
    bool catalog_disclaimer_is_mismatch;
    char catalog_disclaimer_text[128];
    View* catalog_disclaimer_view;
    View* catalog_app_list_view;
    CatalogCategory catalog_category;
    CatalogAppEntry* catalog_apps;
    size_t catalog_app_count;
    size_t catalog_selected;
    size_t catalog_page_offset;
    bool catalog_has_more;
    bool catalog_page_nav_backward;

    View* my_apps_list_view;
    MyAppEntry* my_apps;
    size_t my_apps_count;
    size_t my_apps_selected;
    size_t my_apps_scroll;
    bool my_apps_confirm_delete;

    char github_owner[VALKYRIE_GITHUB_OWNER_MAX];
    char github_repo[VALKYRIE_GITHUB_REPO_MAX];
    View* github_file_list_view;
    GithubFileEntry* github_files;
    size_t github_file_count;
    size_t github_file_selected;
    size_t github_file_scroll;
    bool github_tree_truncated;
} App;

void app_log(App* app, const char* fmt, ...);
void app_log_raw(App* app, const char* text);
void app_render_log(App* app);
bool app_expect_line(App* app, const char* expected, uint32_t timeout_ms);
void app_switch_to_menu(App* app, MenuContext ctx);
void app_show_text_input(App* app, const char* header, TextInputPurpose purpose);
void app_show_text_input_prefill(
    App* app,
    const char* header,
    TextInputPurpose purpose,
    const char* prefill);

void app_menu_item_callback(void* context, uint32_t index);

size_t app_pin_option_count(void);
const char* app_pin_option_label(size_t index);
size_t app_baud_option_count(void);
uint32_t app_baud_option_value(size_t index);

bool app_probe_uart_selected(App* app);

void app_retry_detection(App* app);

void app_start_download(App* app);
