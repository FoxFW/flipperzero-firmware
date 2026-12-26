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
    FoxDownloaderViewMenu,
    FoxDownloaderViewMessage,
    FoxDownloaderViewTerminal,
    FoxDownloaderViewTextInput,
    FoxDownloaderViewConnectSettings,
    FoxDownloaderViewDownloadFound,
    FoxDownloaderViewDownloadProgress,
    FoxDownloaderViewDownloadSettings,
    FoxDownloaderViewDownloadResume,
    FoxDownloaderViewCatalogAppList,
    FoxDownloaderViewMyAppsList,
    FoxDownloaderViewGithubFileList,
    FoxDownloaderViewCatalogDisclaimer,
} FoxDownloaderView;

typedef enum {
    MenuContextMain,
    MenuContextCatalog,
} MenuContext;

typedef enum {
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
    TextInputPurposeTerminalCommand,
    TextInputPurposeHttpDownloadUrl,
    TextInputPurposeGithubRepo,
} TextInputPurpose;

#define FOX_TEXT_INPUT_BUFFER_MAX 320

#define FOX_DOWNLOAD_DIR      "/ext/downloads"
#define FOX_DOWNLOAD_DATA_DIR "/ext/apps_data/fox_file_downloader"
#define FOX_DOWNLOAD_BAUD     115200U
#define FOX_DOWNLOAD_NAME_MAX 64
#define FOX_DOWNLOAD_TYPE_MAX 48
#define FOX_DOWNLOAD_ERR_MAX  64
#define FOX_DOWNLOAD_PATH_MAX 160

#define FOX_DOWNLOAD_CONNECT_TIMEOUT_MS 28000

#define FOX_APPS_DIR "/ext/apps"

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

#define FOX_CATALOG_APP_MAX  25
#define FOX_CATALOG_NAME_MAX 40
#define FOX_CATALOG_DESC_MAX 96
#define FOX_CATALOG_ID_MAX   32
#define FOX_CATALOG_VER_MAX  16

typedef struct {
    char alias[FOX_CATALOG_ID_MAX];
    char name[FOX_CATALOG_NAME_MAX];
    char description[FOX_CATALOG_DESC_MAX];
    char version[FOX_CATALOG_VER_MAX];
    char build_id[FOX_CATALOG_ID_MAX];
} CatalogAppEntry;

#define FOX_MYAPPS_MAX      64
#define FOX_MYAPPS_PATH_MAX 160
#define FOX_MYAPPS_LABEL_MAX 48

typedef struct {
    char path[FOX_MYAPPS_PATH_MAX];
    char label[FOX_MYAPPS_LABEL_MAX];
} MyAppEntry;

#define FOX_GITHUB_FILE_MAX  32
#define FOX_GITHUB_PATH_MAX  160
#define FOX_GITHUB_OWNER_MAX 40
#define FOX_GITHUB_REPO_MAX  60

typedef struct {
    char path[FOX_GITHUB_PATH_MAX];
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
    FoxDownloaderView current_view;

    bool message_view_detecting;
    bool     message_view_not_detected_focus_left;
    bool     message_view_serial_busy;
    bool     message_view_serial_retrying;
    bool     message_view_serial_retry_failed;
    bool     message_view_portal_running;
    bool     message_view_wifi_not_connected;
    uint8_t  serial_busy_countdown;
    FuriTimer* serial_busy_timer;
    FuriTimer* serial_retry_timer;
    View* message_view;

    MenuContext menu_context;
    MenuContext menu_return_context;

    uint32_t main_menu_selected;

    FuriString* log;
    View* terminal_view;
    size_t terminal_scroll;

    TextInputPurpose text_input_purpose;
    char text_input_buffer[FOX_TEXT_INPUT_BUFFER_MAX];

    bool expert_mode;

    View* connect_settings_view;
    uint8_t connect_settings_selected;

    DownloaderSettings download_settings;
    uint8_t download_settings_selected;
    View* download_settings_view;

    DownloadPurpose download_purpose;
    FoxDownloaderView download_return_view;

    bool download_confirmed;
    volatile bool download_connected;
    volatile uint32_t download_connect_attempt_tick;

    char download_url[FOX_TEXT_INPUT_BUFFER_MAX];
    char download_found_name[FOX_DOWNLOAD_NAME_MAX];
    char download_found_type[FOX_DOWNLOAD_TYPE_MAX];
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
    char download_progress_error[FOX_DOWNLOAD_ERR_MAX];
    char download_path[FOX_DOWNLOAD_PATH_MAX];

    char download_resume_url[FOX_TEXT_INPUT_BUFFER_MAX];
    char download_resume_name[FOX_DOWNLOAD_NAME_MAX];
    char download_resume_path[FOX_DOWNLOAD_PATH_MAX];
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

    char github_owner[FOX_GITHUB_OWNER_MAX];
    char github_repo[FOX_GITHUB_REPO_MAX];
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
