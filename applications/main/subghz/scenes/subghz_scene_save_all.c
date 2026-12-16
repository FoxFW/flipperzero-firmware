#include "../subghz_i.h"
#include "../helpers/subghz_custom_event.h"
#include <furi_hal.h>
#include <storage/storage.h>
#include <toolbox/name_generator.h>
#include <string.h>

#define TAG "SubGhzSceneSaveAll"

typedef struct {
    FuriTimer* timer;
    FuriString* folder;
    char body[128];
    char folder_disp[80];
    uint16_t total;
    uint16_t saved;
    uint16_t scan;
    uint16_t count;
    bool done;
} SubGhzSceneSaveAllState;

static SubGhzSceneSaveAllState s_save_all;

static void subghz_scene_save_all_timer_cb(void* context) {
    SubGhz* subghz = context;
    view_dispatcher_send_custom_event(
        subghz->view_dispatcher, SubGhzCustomEventSceneSaveAllTick);
}

static void subghz_scene_save_all_popup_cb(void* context) {
    SubGhz* subghz = context;
    view_dispatcher_send_custom_event(
        subghz->view_dispatcher, SubGhzCustomEventSceneSaveAllExit);
}

static bool subghz_scene_save_all_save_one(SubGhz* subghz, uint16_t idx) {
    FlipperFormat* ff = subghz_history_get_raw_data(subghz->history, idx);
    FuriString* protocol_name = furi_string_alloc();
    if(ff) {
        flipper_format_rewind(ff);
        if(!flipper_format_read_string(ff, "Protocol", protocol_name)) {
            furi_string_set(protocol_name, "Unknown");
        }
    } else {
        furi_string_set(protocol_name, "Unknown");
    }

    char file_name_buf[SUBGHZ_MAX_LEN_NAME] = {0};
    name_generator_make_auto_datetime(
        file_name_buf, SUBGHZ_MAX_LEN_NAME, furi_string_get_cstr(protocol_name), NULL);
    furi_string_free(protocol_name);

    if(subghz->last_settings->file_prefix[0] != '\0') {
        char tmp[SUBGHZ_MAX_LEN_NAME + sizeof(subghz->last_settings->file_prefix)];
        snprintf(tmp, sizeof(tmp), "%s%s", subghz->last_settings->file_prefix, file_name_buf);
        strncpy(file_name_buf, tmp, SUBGHZ_MAX_LEN_NAME - 1);
        file_name_buf[SUBGHZ_MAX_LEN_NAME - 1] = '\0';
    }

    Storage* storage = furi_record_open(RECORD_STORAGE);
    FuriString* path = furi_string_alloc();
    furi_string_printf(
        path,
        "%s/%s%s",
        furi_string_get_cstr(s_save_all.folder),
        file_name_buf,
        SUBGHZ_APP_FILENAME_EXTENSION);
    uint16_t n = 1;
    while(storage_common_stat(storage, furi_string_get_cstr(path), NULL) == FSE_OK) {
        furi_string_printf(
            path,
            "%s/%s_%u%s",
            furi_string_get_cstr(s_save_all.folder),
            file_name_buf,
            n++,
            SUBGHZ_APP_FILENAME_EXTENSION);
    }
    furi_record_close(RECORD_STORAGE);

    bool ok =
        subghz_history_copy_item_to_file(subghz->history, idx, furi_string_get_cstr(path));
    furi_string_free(path);
    if(ok) subghz_history_set_user_saved(subghz->history, idx, true);
    return ok;
}

static void subghz_scene_save_all_show_done(SubGhz* subghz) {
    Popup* popup = subghz->popup;
    snprintf(
        s_save_all.body,
        sizeof(s_save_all.body),
        "%u files saved to:\n%s",
        s_save_all.saved,
        s_save_all.folder_disp);
    popup_set_header(popup, "SAVE COMPLETE", 64, 8, AlignCenter, AlignTop);
    popup_set_text(popup, s_save_all.body, 64, 24, AlignCenter, AlignTop);
    popup_set_context(popup, subghz);
    popup_set_callback(popup, subghz_scene_save_all_popup_cb);
    s_save_all.done = true;
}

void subghz_scene_save_all_on_enter(void* context) {
    SubGhz* subghz = context;
    Popup* popup = subghz->popup;

    subghz->state_notifications = SubGhzNotificationStateIDLE;

    memset(&s_save_all, 0, sizeof(s_save_all));
    s_save_all.folder = furi_string_alloc();

    s_save_all.count = subghz_history_get_item(subghz->history);
    for(uint16_t i = 0; i < s_save_all.count; i++) {
        if(!subghz_history_is_user_saved(subghz->history, i)) s_save_all.total++;
    }

    DateTime dt;
    furi_hal_rtc_get_datetime(&dt);
    snprintf(
        s_save_all.folder_disp,
        sizeof(s_save_all.folder_disp),
        "/subghz/SaveAll_%04u%02u%02u_%02u%02u%02u",
        dt.year,
        dt.month,
        dt.day,
        dt.hour,
        dt.minute,
        dt.second);
    furi_string_printf(
        s_save_all.folder,
        "%s/SaveAll_%04u%02u%02u_%02u%02u%02u",
        SUBGHZ_APP_FOLDER,
        dt.year,
        dt.month,
        dt.day,
        dt.hour,
        dt.minute,
        dt.second);

    popup_reset(popup);

    if(s_save_all.total == 0) {
        s_save_all.done = true;
        snprintf(s_save_all.body, sizeof(s_save_all.body), "No new signals to save.");
        popup_set_header(popup, "SAVE ALL", 64, 8, AlignCenter, AlignTop);
        popup_set_text(popup, s_save_all.body, 64, 28, AlignCenter, AlignTop);
        popup_set_context(popup, subghz);
        popup_set_callback(popup, subghz_scene_save_all_popup_cb);
        view_dispatcher_switch_to_view(subghz->view_dispatcher, SubGhzViewIdPopup);
        return;
    }

    Storage* storage = furi_record_open(RECORD_STORAGE);
    storage_simply_mkdir(storage, SUBGHZ_APP_FOLDER);
    storage_simply_mkdir(storage, furi_string_get_cstr(s_save_all.folder));
    furi_record_close(RECORD_STORAGE);

    snprintf(
        s_save_all.body, sizeof(s_save_all.body), "Processing (%u/%u)", s_save_all.saved, s_save_all.total);
    popup_set_header(popup, "SAVING ALL SIGNALS", 64, 8, AlignCenter, AlignTop);
    popup_set_text(popup, s_save_all.body, 64, 30, AlignCenter, AlignCenter);
    view_dispatcher_switch_to_view(subghz->view_dispatcher, SubGhzViewIdPopup);

    s_save_all.timer =
        furi_timer_alloc(subghz_scene_save_all_timer_cb, FuriTimerTypePeriodic, subghz);
    furi_timer_start(s_save_all.timer, furi_ms_to_ticks(40));
}

bool subghz_scene_save_all_on_event(void* context, SceneManagerEvent event) {
    SubGhz* subghz = context;
    if(event.type == SceneManagerEventTypeCustom) {
        if(event.event == SubGhzCustomEventSceneSaveAllTick) {
            if(s_save_all.done) return true;
            while(s_save_all.scan < s_save_all.count &&
                  subghz_history_is_user_saved(subghz->history, s_save_all.scan)) {
                s_save_all.scan++;
            }
            if(s_save_all.scan < s_save_all.count) {
                if(subghz_scene_save_all_save_one(subghz, s_save_all.scan)) s_save_all.saved++;
                s_save_all.scan++;
                snprintf(
                    s_save_all.body,
                    sizeof(s_save_all.body),
                    "Processing (%u/%u)",
                    s_save_all.saved,
                    s_save_all.total);
                popup_set_text(
                    subghz->popup, s_save_all.body, 64, 30, AlignCenter, AlignCenter);
            }
            if(s_save_all.scan >= s_save_all.count) {
                if(s_save_all.timer) {
                    furi_timer_stop(s_save_all.timer);
                    furi_timer_free(s_save_all.timer);
                    s_save_all.timer = NULL;
                }
                subghz_scene_save_all_show_done(subghz);
            }
            return true;
        } else if(event.event == SubGhzCustomEventSceneSaveAllExit) {
            if(!scene_manager_search_and_switch_to_previous_scene(
                   subghz->scene_manager, SubGhzSceneReceiver) &&
               !scene_manager_search_and_switch_to_previous_scene(
                   subghz->scene_manager, SubGhzSceneReceiverDual)) {
                scene_manager_previous_scene(subghz->scene_manager);
            }
            return true;
        }
    }
    return false;
}

void subghz_scene_save_all_on_exit(void* context) {
    SubGhz* subghz = context;
    if(s_save_all.timer) {
        furi_timer_stop(s_save_all.timer);
        furi_timer_free(s_save_all.timer);
        s_save_all.timer = NULL;
    }
    if(s_save_all.folder) {
        furi_string_free(s_save_all.folder);
        s_save_all.folder = NULL;
    }
    popup_reset(subghz->popup);
}
