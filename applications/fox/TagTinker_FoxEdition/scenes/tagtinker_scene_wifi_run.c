#include "../tagtinker_app.h"
#include "../wifi/tagtinker_wifi.h"
#include "../wifi/tagtinker_wifi_bmp.h"

#include <string.h>
#include <stdio.h>
#include <stdlib.h>

#define EVT_GENERATE     0xD0u
#define EVT_PARAM_STRING 0xD1u
#define EVT_TEXT_DONE    0xD2u

static int8_t s_string_param_being_edited = -1;
static bool s_sub_view_shown = false;

static TagTinkerWifiPlugin* current_plugin(TagTinkerApp* app) {
    return app->wifi_plugin;
}

static VariableItem* s_param_items[6];

static void item_changed_enum(VariableItem* item) {
    TagTinkerApp* app = variable_item_get_context(item);
    TagTinkerWifiPlugin* p = current_plugin(app);
    if(!p) return;

    for(uint8_t i = 0; i < p->param_count; i++) {
        if(s_param_items[i] != item) continue;
        const TtWifiParam* sp = &p->params[i];
        uint8_t idx = variable_item_get_current_value_index(item);
        if(idx >= sp->option_count) idx = 0;
        const char* opt = sp->options[idx];
        variable_item_set_current_value_text(item, opt);
        strncpy(app->wifi_param_values[i], opt, sizeof(app->wifi_param_values[i]) - 1);
        app->wifi_param_values[i][sizeof(app->wifi_param_values[i]) - 1] = 0;
        break;
    }
}

static void item_changed_bool(VariableItem* item) {
    TagTinkerApp* app = variable_item_get_context(item);
    TagTinkerWifiPlugin* p = current_plugin(app);
    if(!p) return;
    for(uint8_t i = 0; i < p->param_count; i++) {
        if(s_param_items[i] != item) continue;
        uint8_t idx = variable_item_get_current_value_index(item);
        variable_item_set_current_value_text(item, idx ? "On" : "Off");
        strcpy(app->wifi_param_values[i], idx ? "1" : "0");
        break;
    }
}

static void item_changed_int(VariableItem* item) {
    TagTinkerApp* app = variable_item_get_context(item);
    TagTinkerWifiPlugin* p = current_plugin(app);
    if(!p) return;
    for(uint8_t i = 0; i < p->param_count; i++) {
        if(s_param_items[i] != item) continue;
        const TtWifiParam* sp = &p->params[i];
        int32_t v = sp->int_min + variable_item_get_current_value_index(item);
        char buf[16]; snprintf(buf, sizeof(buf), "%ld", (long)v);
        variable_item_set_current_value_text(item, buf);
        strncpy(app->wifi_param_values[i], buf, sizeof(app->wifi_param_values[i]) - 1);
        break;
    }
}

static void item_enter_cb(void* ctx, uint32_t index) {
    TagTinkerApp* app = ctx;
    TagTinkerWifiPlugin* p = current_plugin(app);
    if(!p) return;

    if(index < p->param_count) {
        const TtWifiParam* sp = &p->params[index];
        if(sp->type != TT_PARAM_STRING) return;
        s_string_param_being_edited = (int8_t)index;
        view_dispatcher_send_custom_event(app->view_dispatcher, EVT_PARAM_STRING);
    } else {
        view_dispatcher_send_custom_event(app->view_dispatcher, EVT_GENERATE);
    }
}

static void seed_param_value(TagTinkerApp* app, const TtWifiParam* sp, uint8_t i) {

    if(app->wifi_param_values[i][0] != 0) return;
    strncpy(app->wifi_param_values[i], sp->default_value,
            sizeof(app->wifi_param_values[i]) - 1);
    app->wifi_param_values[i][sizeof(app->wifi_param_values[i]) - 1] = 0;
}

static void build_param_list(TagTinkerApp* app) {
    VariableItemList* list = app->var_item_list;
    variable_item_list_reset(list);
    memset(s_param_items, 0, sizeof(s_param_items));

    TagTinkerWifiPlugin* p = current_plugin(app);
    if(!p) return;

    for(uint8_t i = 0; i < p->param_count; i++) {
        const TtWifiParam* sp = &p->params[i];
        seed_param_value(app, sp, i);
        VariableItem* it = NULL;

        if(sp->type == TT_PARAM_ENUM) {
            it = variable_item_list_add(list, sp->label, sp->option_count,
                                        item_changed_enum, app);

            uint8_t sel = 0;
            for(uint8_t j = 0; j < sp->option_count; j++) {
                if(strcmp(app->wifi_param_values[i], sp->options[j]) == 0) {
                    sel = j; break;
                }
            }
            variable_item_set_current_value_index(it, sel);
            variable_item_set_current_value_text(it, sp->options[sel]);
        } else if(sp->type == TT_PARAM_BOOL) {
            it = variable_item_list_add(list, sp->label, 2, item_changed_bool, app);
            uint8_t sel = (app->wifi_param_values[i][0] == '1') ? 1 : 0;
            variable_item_set_current_value_index(it, sel);
            variable_item_set_current_value_text(it, sel ? "On" : "Off");
        } else if(sp->type == TT_PARAM_INT) {
            int32_t range = sp->int_max - sp->int_min + 1;
            if(range <= 0 || range > 100) range = 1;
            it = variable_item_list_add(list, sp->label, (uint8_t)range,
                                        item_changed_int, app);
            int32_t cur = atoi(app->wifi_param_values[i]);
            if(cur < sp->int_min) cur = sp->int_min;
            uint8_t idx = (uint8_t)(cur - sp->int_min);
            variable_item_set_current_value_index(it, idx);
            char buf[16]; snprintf(buf, sizeof(buf), "%ld", (long)cur);
            variable_item_set_current_value_text(it, buf);
        } else {

            it = variable_item_list_add(list, sp->label, 1, NULL, app);
            variable_item_set_current_value_text(it,
                app->wifi_param_values[i][0] ? app->wifi_param_values[i] : "(set)");
        }
        s_param_items[i] = it;
    }
    variable_item_list_add(list, ">> Generate <<", 0, NULL, app);
    variable_item_list_set_enter_callback(list, item_enter_cb, app);
}

static char s_text_buf[64];

static void text_done_cb(void* ctx) {
    TagTinkerApp* app = ctx;
    view_dispatcher_send_custom_event(app->view_dispatcher, EVT_TEXT_DONE);
}

static void open_text_input_for_param(TagTinkerApp* app, uint8_t i) {
    text_input_reset(app->text_input);
    TagTinkerWifiPlugin* p = current_plugin(app);
    text_input_set_header_text(app->text_input, p->params[i].label);
    strncpy(s_text_buf, app->wifi_param_values[i], sizeof(s_text_buf) - 1);
    s_text_buf[sizeof(s_text_buf) - 1] = 0;
    text_input_set_result_callback(
        app->text_input, text_done_cb, app, s_text_buf, sizeof(s_text_buf), false);
    view_dispatcher_switch_to_view(app->view_dispatcher, TagTinkerViewTextInput);
    s_sub_view_shown = true;
}

static void show_popup(TagTinkerApp* app, const char* header, const char* text) {
    popup_reset(app->popup);
    popup_set_header(app->popup, header, 64, 6, AlignCenter, AlignTop);
    popup_set_text(app->popup, text, 64, 32, AlignCenter, AlignCenter);
    view_dispatcher_switch_to_view(app->view_dispatcher, TagTinkerViewPopup);
    s_sub_view_shown = true;
}

static void show_progress_popup(TagTinkerApp* app) {
    snprintf(
        app->wifi_popup_text,
        sizeof(app->wifi_popup_text),
        "%u%%\n%s",
        app->wifi_progress_pct,
        app->wifi_progress_msg);
    show_popup(app, "WiFi Plugin", app->wifi_popup_text);
}

static void show_params(TagTinkerApp* app) {
    s_sub_view_shown = false;
    build_param_list(app);
    view_dispatcher_switch_to_view(app->view_dispatcher, TagTinkerViewVarItemList);
}

static void start_run(TagTinkerApp* app) {
    TagTinkerWifiPlugin* p = current_plugin(app);
    if(!p) return;

    uint16_t tw = app->esl_width  ? app->esl_width  : 296;
    uint16_t th = app->esl_height ? app->esl_height : 128;

    uint8_t accent = TT_ACCENT_NONE;
    if(app->selected_target >= 0 && app->selected_target < app->target_count) {
        const TagTinkerTarget* t = &app->targets[app->selected_target];
        if(tagtinker_target_supports_accent(t)) {
            accent = (t->profile.color == TagTinkerTagColorYellow)
                         ? TT_ACCENT_YELLOW
                         : TT_ACCENT_RED;
        }
    }

    TtWifiKV kv[6];
    uint8_t n = 0;
    for(uint8_t i = 0; i < p->param_count && i < 6; i++) {
        kv[n].key = p->params[i].key;
        kv[n].value = app->wifi_param_values[i];
        n++;
    }

    app->wifi_progress_pct = 0;
    app->wifi_progress_msg = "Starting...";
    app->wifi_last_error[0] = 0;
    app->wifi_run_in_flight = true;

    show_progress_popup(app);

    tagtinker_wifi_run_plugin(app->wifi, p->id, tw, th, accent, kv, n);
}

void tagtinker_scene_wifi_run_on_enter(void* ctx) {
    TagTinkerApp* app = ctx;
    s_string_param_being_edited = -1;

    memset(app->wifi_param_values, 0, sizeof(app->wifi_param_values));

    show_params(app);
}

bool tagtinker_scene_wifi_run_on_event(void* ctx, SceneManagerEvent event) {
    TagTinkerApp* app = ctx;
    if(event.type == SceneManagerEventTypeBack && s_sub_view_shown) {
        if(app->wifi_run_in_flight) {
            app->wifi_run_in_flight = false;
            tagtinker_wifi_cancel(app->wifi);
        }
        show_params(app);
        return true;
    }
    if(event.type != SceneManagerEventTypeCustom) return false;

    switch(event.event) {
    case EVT_PARAM_STRING:
        if(s_string_param_being_edited >= 0)
            open_text_input_for_param(app, (uint8_t)s_string_param_being_edited);
        return true;
    case EVT_TEXT_DONE: {
        if(s_string_param_being_edited >= 0) {
            uint8_t i = (uint8_t)s_string_param_being_edited;
            strncpy(app->wifi_param_values[i], s_text_buf,
                    sizeof(app->wifi_param_values[i]) - 1);
            app->wifi_param_values[i][sizeof(app->wifi_param_values[i]) - 1] = 0;
        }
        s_string_param_being_edited = -1;
        show_params(app);
        return true;
    }
    case EVT_GENERATE:
        start_run(app);
        return true;
    case TAGTINKER_EVT_WIFI_PROGRESS:
        if(app->wifi_run_in_flight) show_progress_popup(app);
        return true;
    case TAGTINKER_EVT_WIFI_ERROR:
        if(app->wifi_run_in_flight) {
            app->wifi_run_in_flight = false;
            show_popup(app, "Error", app->wifi_last_error);
        }
        return true;
    case TAGTINKER_EVT_WIFI_DONE: {
        if(!app->wifi_run_in_flight) return true;
        app->wifi_run_in_flight = false;

        if(app->selected_target < 0 || app->selected_target >= app->target_count) {
            strncpy(app->wifi_last_error,
                    "No saved tags - scan one in Targeted Payloads first",
                    sizeof(app->wifi_last_error) - 1);
            show_popup(app, "Error", app->wifi_last_error);
            return true;
        }
        const TagTinkerTarget* t = &app->targets[app->selected_target];
        tagtinker_prepare_bmp_tx(app, t->plid, TAGTINKER_WIFI_TMP_BMP,
                                 app->esl_width, app->esl_height, app->img_page);
        scene_manager_next_scene(app->scene_manager, TagTinkerSceneTransmit);
        return true;
    }
    }
    return false;
}

void tagtinker_scene_wifi_run_on_exit(void* ctx) {
    TagTinkerApp* app = ctx;

    if(app->wifi_run_in_flight && app->wifi) tagtinker_wifi_cancel(app->wifi);
    app->wifi_run_in_flight = false;
    s_sub_view_shown = false;
    variable_item_list_reset(app->var_item_list);
    popup_reset(app->popup);
    text_input_reset(app->text_input);
}
