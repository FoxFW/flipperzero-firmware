#include "../tagtinker_app.h"
#include "../wifi/tagtinker_wifi.h"
#include "../wifi/tagtinker_wifi_bmp.h"
#include "tagtinker_icons.h"

#include <gui/elements.h>
#include <string.h>
#include <stdio.h>

#define EVT_PLUGIN_BASE  0x100u
#define EVT_REFRESH      0x120u
#define EVT_ONLINE       0x201u
#define EVT_OFFLINE      0x202u
#define EVT_NO_BOARD     0x203u
#define EVT_PLUGINS      0x204u
#define EVT_LIST_FAILED  0x205u
#define EVT_MSG_BUTTON   0x206u

typedef enum {
    WifiMsgChecking,
    WifiMsgLoading,
    WifiMsgOffline,
    WifiMsgNoBoard,
    WifiMsgBusy,
    WifiMsgNoMemory,
    WifiMsgError,
} WifiMsg;

typedef struct {
    WifiMsg msg;
    char error[64];
} WifiMsgModel;

typedef struct {
    const char* lines[3];
    const char* button;
} WifiMsgText;

static const WifiMsgText wifi_msg_text[] = {
    [WifiMsgChecking] = {{"Checking WiFi...", NULL, NULL}, NULL},
    [WifiMsgLoading] = {{"Loading plugins...", NULL, NULL}, NULL},
    [WifiMsgOffline] = {{"WiFi not connected", "Open FoxHUB to connect", NULL}, "FoxHUB"},
    [WifiMsgNoBoard] =
        {{"Fox ESP32 Firmware", "required on ESP32", "connected via GPIO."}, "Retry"},
    [WifiMsgBusy] = {{"Serial Busy.", "Close the other app", "using the ESP32."}, "Retry"},
    [WifiMsgNoMemory] = {{"Not enough memory", "Restart the Flipper", "and try again."}, "Back"},
    [WifiMsgError] = {{"Could not load plugins", NULL, NULL}, "Retry"},
};

static TagTinkerWifiBmpWriter s_bmp_writer;

static void draw_button(Canvas* canvas, const char* label) {
    const Icon* icon = &I_ButtonCenter_7x7;
    int32_t icon_w = icon_get_width(icon);
    int32_t icon_h = icon_get_height(icon);
    int32_t content_w = icon_w + 3 + (int32_t)canvas_string_width(canvas, label);
    int32_t btn_w = content_w + 20;
    int32_t btn_h = 14;
    int32_t btn_x = (128 - btn_w) / 2;
    int32_t btn_y = 64 - btn_h - 1;

    canvas_set_color(canvas, ColorBlack);
    canvas_draw_rbox(canvas, btn_x, btn_y, btn_w, btn_h, 3);
    canvas_set_color(canvas, ColorWhite);
    canvas_draw_icon(canvas, btn_x + 10, btn_y + (btn_h - icon_h) / 2, icon);
    canvas_draw_str_aligned(
        canvas, btn_x + 13 + icon_w, btn_y + btn_h / 2, AlignLeft, AlignCenter, label);
    canvas_set_color(canvas, ColorBlack);
}

static void wifi_msg_draw_cb(Canvas* canvas, void* _model) {
    const WifiMsgModel* model = _model;
    const WifiMsgText* text = &wifi_msg_text[model->msg];

    canvas_clear(canvas);
    canvas_set_font(canvas, FontSecondary);

    if(model->msg == WifiMsgError) {
        canvas_draw_str_aligned(canvas, 64, 10, AlignCenter, AlignCenter, text->lines[0]);
        elements_multiline_text_aligned(canvas, 64, 28, AlignCenter, AlignCenter, model->error);
    } else {
        uint8_t count = 0;
        while(count < 3 && text->lines[count]) count++;
        int32_t y = (text->button ? 25 : 32) - (count - 1) * 6;
        for(uint8_t i = 0; i < count; i++) {
            canvas_draw_str_aligned(canvas, 64, y + i * 12, AlignCenter, AlignCenter, text->lines[i]);
        }
    }

    if(text->button) draw_button(canvas, text->button);
}

static bool wifi_msg_input_cb(InputEvent* event, void* context) {
    TagTinkerApp* app = context;
    if(event->key != InputKeyOk || event->type != InputTypeShort) return false;
    view_dispatcher_send_custom_event(app->view_dispatcher, EVT_MSG_BUTTON);
    return true;
}

static void show_message(TagTinkerApp* app, WifiMsg msg) {
    if(!app->wifi_msg_view_allocated) {
        view_allocate_model(app->wifi_msg_view, ViewModelTypeLocking, sizeof(WifiMsgModel));
        view_set_context(app->wifi_msg_view, app);
        view_set_draw_callback(app->wifi_msg_view, wifi_msg_draw_cb);
        view_set_input_callback(app->wifi_msg_view, wifi_msg_input_cb);
        app->wifi_msg_view_allocated = true;
    }

    WifiMsgModel* model = view_get_model(app->wifi_msg_view);
    model->msg = msg;
    strncpy(model->error, app->wifi_last_error, sizeof(model->error) - 1);
    model->error[sizeof(model->error) - 1] = 0;
    view_commit_model(app->wifi_msg_view, true);

    view_dispatcher_switch_to_view(app->view_dispatcher, TagTinkerViewWifiMessage);
}

static WifiMsg shown_message(TagTinkerApp* app) {
    WifiMsgModel* model = view_get_model(app->wifi_msg_view);
    WifiMsg msg = model->msg;
    view_commit_model(app->wifi_msg_view, false);
    return msg;
}

static void set_error(TagTinkerApp* app, const char* text) {
    strncpy(app->wifi_last_error, text ? text : "", sizeof(app->wifi_last_error) - 1);
    app->wifi_last_error[sizeof(app->wifi_last_error) - 1] = 0;
}

static void post(TagTinkerApp* app, uint32_t event) {
    view_dispatcher_send_custom_event(app->view_dispatcher, event);
}

static bool wifi_event_cb(const TtWifiEvent* e, void* user) {
    TagTinkerApp* app = user;
    switch(e->type) {
    case TtWifiEvtOnline:
        post(app, EVT_ONLINE);
        return true;
    case TtWifiEvtOffline:
        post(app, EVT_OFFLINE);
        return true;
    case TtWifiEvtNoBoard:
        post(app, EVT_NO_BOARD);
        return true;
    case TtWifiEvtPlugins:
        post(app, EVT_PLUGINS);
        return true;
    case TtWifiEvtListFailed:
        set_error(app, e->text);
        post(app, EVT_LIST_FAILED);
        return true;
    case TtWifiEvtProgress:
        app->wifi_progress_pct = e->percent;
        app->wifi_progress_msg = e->text;
        post(app, TAGTINKER_EVT_WIFI_PROGRESS);
        return true;
    case TtWifiEvtResultBegin: {
        bool yellow = app->selected_target >= 0 && app->selected_target < app->target_count &&
                      app->targets[app->selected_target].profile.color == TagTinkerTagColorYellow;
        return tagtinker_wifi_bmp_open(
            &s_bmp_writer,
            e->width,
            e->height,
            e->planes,
            yellow ? 0xF0 : 0xE0,
            yellow ? 0xC0 : 0x10,
            0x10);
    }
    case TtWifiEvtResultChunk:
        return tagtinker_wifi_bmp_chunk(&s_bmp_writer, e->data, e->data_len);
    case TtWifiEvtResultEnd:
        if(!tagtinker_wifi_bmp_close(&s_bmp_writer)) return false;
        post(app, TAGTINKER_EVT_WIFI_DONE);
        return true;
    case TtWifiEvtResultAbort:
        tagtinker_wifi_bmp_abort(&s_bmp_writer);
        return true;
    case TtWifiEvtRunFailed:
        set_error(app, e->text);
        post(app, TAGTINKER_EVT_WIFI_ERROR);
        return true;
    }
    return false;
}

static void wifi_plugins_submenu_cb(void* ctx, uint32_t index) {
    TagTinkerApp* app = ctx;
    view_dispatcher_send_custom_event(app->view_dispatcher, index);
}

static void show_plugins(TagTinkerApp* app) {
    submenu_reset(app->submenu);
    submenu_set_header(app->submenu, "WiFi Plugins");
    uint8_t count = tagtinker_wifi_plugin_count(app->wifi);
    for(uint8_t i = 0; i < count; i++) {
        submenu_add_item(
            app->submenu,
            tagtinker_wifi_plugin_name(app->wifi, i),
            EVT_PLUGIN_BASE + i,
            wifi_plugins_submenu_cb,
            app);
    }
    submenu_add_item(app->submenu, "Refresh Plugins", EVT_REFRESH, wifi_plugins_submenu_cb, app);
    submenu_set_selected_item(
        app->submenu, scene_manager_get_scene_state(app->scene_manager, TagTinkerSceneWifiPlugins));
    view_dispatcher_switch_to_view(app->view_dispatcher, TagTinkerViewSubmenu);
}

static void start_check(TagTinkerApp* app) {
    if(!app->wifi) {
        if(!tagtinker_wifi_has_memory()) {
            show_message(app, WifiMsgNoMemory);
            return;
        }
        app->wifi = tagtinker_wifi_alloc(wifi_event_cb, app);
        if(!app->wifi) {
            show_message(app, WifiMsgBusy);
            return;
        }
    }
    show_message(app, WifiMsgChecking);
    tagtinker_wifi_check(app->wifi);
}

void tagtinker_wifi_stop(TagTinkerApp* app) {
    tagtinker_wifi_free(app->wifi);
    app->wifi = NULL;
    tagtinker_wifi_bmp_abort(&s_bmp_writer);
    free(app->wifi_plugin);
    app->wifi_plugin = NULL;
}

void tagtinker_scene_wifi_plugins_on_enter(void* ctx) {
    TagTinkerApp* app = ctx;

    if(app->wifi && tagtinker_wifi_plugin_count(app->wifi) > 0) {
        show_plugins(app);
        return;
    }
    scene_manager_set_scene_state(
        app->scene_manager, TagTinkerSceneWifiPlugins, EVT_PLUGIN_BASE);
    start_check(app);
}

bool tagtinker_scene_wifi_plugins_on_event(void* ctx, SceneManagerEvent event) {
    TagTinkerApp* app = ctx;
    if(event.type != SceneManagerEventTypeCustom) return false;

    switch(event.event) {
    case EVT_ONLINE:
        show_message(app, WifiMsgLoading);
        tagtinker_wifi_list_plugins(app->wifi);
        return true;
    case EVT_OFFLINE:
        show_message(app, WifiMsgOffline);
        return true;
    case EVT_NO_BOARD:
        show_message(app, WifiMsgNoBoard);
        return true;
    case EVT_PLUGINS:
        show_plugins(app);
        return true;
    case EVT_LIST_FAILED:
        show_message(app, WifiMsgError);
        return true;
    case EVT_REFRESH:
        scene_manager_set_scene_state(
            app->scene_manager, TagTinkerSceneWifiPlugins, EVT_PLUGIN_BASE);
        start_check(app);
        return true;
    case EVT_MSG_BUTTON:
        switch(shown_message(app)) {
        case WifiMsgOffline:
            app->launch_foxhub = true;
            view_dispatcher_stop(app->view_dispatcher);
            break;
        case WifiMsgNoBoard:
        case WifiMsgBusy:
        case WifiMsgError:
            start_check(app);
            break;
        case WifiMsgNoMemory:
            scene_manager_previous_scene(app->scene_manager);
            break;
        default:
            break;
        }
        return true;
    }

    if(event.event >= EVT_PLUGIN_BASE && event.event < EVT_PLUGIN_BASE + TT_WIFI_MAX_PLUGINS) {
        scene_manager_set_scene_state(
            app->scene_manager, TagTinkerSceneWifiPlugins, event.event);
        if(!app->wifi_plugin) app->wifi_plugin = malloc(sizeof(TagTinkerWifiPlugin));
        if(tagtinker_wifi_plugin_load(
               app->wifi, (uint8_t)(event.event - EVT_PLUGIN_BASE), app->wifi_plugin)) {
            scene_manager_next_scene(app->scene_manager, TagTinkerSceneWifiRun);
        }
        return true;
    }
    return false;
}

void tagtinker_scene_wifi_plugins_on_exit(void* ctx) {
    TagTinkerApp* app = ctx;
    submenu_reset(app->submenu);
}
