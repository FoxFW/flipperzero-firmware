#include "../subghz_i.h"
#include <loader/loader.h>
#include <storage/storage.h>

void subghz_blank_transition_draw_cb(Canvas* canvas, void* ctx);

#define SUBGHZ_HITAG2_HELL_FAP_PATH EXT_PATH("apps/System/Includes/fox_hitag2_hell.fap")
#define FIAT_RECOVER_CKPT_DIR EXT_PATH("apps_data/subghz/fiat_recover")
#define FIAT_KM_EV_RESET_YES 0xE1U
#define FIAT_KM_EV_RESET_NO  0xE2U

enum SubmenuIndex {
    SubmenuIndexHitag2Hell,
    SubmenuIndexRecover,
    SubmenuIndexRecoverBt,
    SubmenuIndexManual,
    SubmenuIndexSendRaw,
    SubmenuIndexResetData,
};

static void subghz_scene_fiat_v1_key_method_submenu_callback(void* context, uint32_t index) {
    SubGhz* subghz = context;
    view_dispatcher_send_custom_event(subghz->view_dispatcher, index);
}

static void fiat_km_confirm_cb(GuiButtonType result, InputType type, void* context) {
    SubGhz* subghz = context;
    if(type != InputTypeShort) return;
    view_dispatcher_send_custom_event(
        subghz->view_dispatcher,
        (result == GuiButtonTypeRight) ? FIAT_KM_EV_RESET_YES : FIAT_KM_EV_RESET_NO);
}

static void fiat_km_reset_data(void) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    storage_simply_remove_recursive(storage, FIAT_RECOVER_CKPT_DIR);
    furi_record_close(RECORD_STORAGE);
}

void subghz_scene_fiat_v1_key_method_on_enter(void* context) {
    SubGhz* subghz = context;

    submenu_add_item(
        subghz->submenu,
        "Send Raw (Replay)",
        SubmenuIndexSendRaw,
        subghz_scene_fiat_v1_key_method_submenu_callback,
        subghz);

    {
        Storage* storage = furi_record_open(RECORD_STORAGE);
        bool has_hitag2_hell = storage_file_exists(storage, SUBGHZ_HITAG2_HELL_FAP_PATH);
        furi_record_close(RECORD_STORAGE);
        if(has_hitag2_hell) {
            submenu_add_item(
                subghz->submenu,
                "Recover Key (Hitag2Hell)",
                SubmenuIndexHitag2Hell,
                subghz_scene_fiat_v1_key_method_submenu_callback,
                subghz);
        }
    }
    submenu_add_item(
        subghz->submenu,
        "Recover Key (Auto)",
        SubmenuIndexRecover,
        subghz_scene_fiat_v1_key_method_submenu_callback,
        subghz);
    submenu_add_item(
        subghz->submenu,
        "ESP32 Recover Key",
        SubmenuIndexRecoverBt,
        subghz_scene_fiat_v1_key_method_submenu_callback,
        subghz);
    submenu_add_item(
        subghz->submenu,
        "Enter Key Manually",
        SubmenuIndexManual,
        subghz_scene_fiat_v1_key_method_submenu_callback,
        subghz);
    submenu_add_item(
        subghz->submenu,
        "Reset Recovery Data",
        SubmenuIndexResetData,
        subghz_scene_fiat_v1_key_method_submenu_callback,
        subghz);

    if(scene_manager_get_scene_state(subghz->scene_manager, SubGhzSceneFiatV1KeyMethod) ==
       SUBGHZ_FIAT_V1_KEYMETHOD_RETURN_SELECT) {
        submenu_set_selected_item(subghz->submenu, SubmenuIndexHitag2Hell);
        scene_manager_set_scene_state(subghz->scene_manager, SubGhzSceneFiatV1KeyMethod, 0);
    }

    view_dispatcher_switch_to_view(subghz->view_dispatcher, SubGhzViewIdMenu);
}

bool subghz_scene_fiat_v1_key_method_on_event(void* context, SceneManagerEvent event) {
    SubGhz* subghz = context;

    if(event.type == SceneManagerEventTypeCustom) {
        if(event.event == SubmenuIndexRecover) {
            scene_manager_set_scene_state(
                subghz->scene_manager, SubGhzSceneFiatV1KeyMethod, SubmenuIndexRecover);
            scene_manager_next_scene(subghz->scene_manager, SubGhzSceneFiatV1Recover);
            return true;
        } else if(event.event == SubmenuIndexRecoverBt) {
            scene_manager_set_scene_state(
                subghz->scene_manager, SubGhzSceneFiatV1KeyMethod, SubmenuIndexRecoverBt);
            scene_manager_next_scene(subghz->scene_manager, SubGhzSceneFiatV1RecoverBt);
            return true;
        } else if(event.event == SubmenuIndexManual) {
            scene_manager_set_scene_state(
                subghz->scene_manager, SubGhzSceneFiatV1KeyMethod, SubmenuIndexManual);
            scene_manager_next_scene(subghz->scene_manager, SubGhzSceneFiatV1Key);
            return true;
        } else if(event.event == SubmenuIndexSendRaw) {
            scene_manager_set_scene_state(
                subghz->scene_manager, SubGhzSceneFiatV1KeyMethod, SubmenuIndexSendRaw);
            scene_manager_next_scene(subghz->scene_manager, SubGhzSceneFiatV1RawReplay);
            return true;
        } else if(event.event == SubmenuIndexResetData) {
            widget_reset(subghz->widget);
            widget_add_text_box_element(
                subghz->widget,
                0,
                0,
                128,
                42,
                AlignCenter,
                AlignTop,
                "\e#Reset data?\e#\nClears all saved\ncheckpoints + logs.",
                true);
            widget_add_button_element(
                subghz->widget, GuiButtonTypeLeft, "Cancel", fiat_km_confirm_cb, subghz);
            widget_add_button_element(
                subghz->widget, GuiButtonTypeRight, "Reset", fiat_km_confirm_cb, subghz);
            view_dispatcher_switch_to_view(subghz->view_dispatcher, SubGhzViewIdWidget);
            return true;
        } else if(event.event == FIAT_KM_EV_RESET_YES) {
            fiat_km_reset_data();
            view_dispatcher_switch_to_view(subghz->view_dispatcher, SubGhzViewIdMenu);
            return true;
        } else if(event.event == FIAT_KM_EV_RESET_NO) {
            view_dispatcher_switch_to_view(subghz->view_dispatcher, SubGhzViewIdMenu);
            return true;
        } else if(event.event == SubmenuIndexHitag2Hell) {
            scene_manager_set_scene_state(
                subghz->scene_manager, SubGhzSceneFiatV1KeyMethod, SubmenuIndexHitag2Hell);

            if(!subghz->blank_transition_viewport) {
                subghz->blank_transition_viewport = view_port_alloc();
                view_port_draw_callback_set(
                    subghz->blank_transition_viewport, subghz_blank_transition_draw_cb, NULL);
                gui_add_view_port(
                    subghz->gui, subghz->blank_transition_viewport, GuiLayerFullscreen);
                view_port_update(subghz->blank_transition_viewport);
            }

            Loader* loader = furi_record_open(RECORD_LOADER);
            loader_enqueue_launch(
                loader,
                SUBGHZ_HITAG2_HELL_FAP_PATH,
                furi_string_get_cstr(subghz->file_path),
                LoaderDeferredLaunchFlagNone);
            furi_record_close(RECORD_LOADER);

            scene_manager_stop(subghz->scene_manager);
            view_dispatcher_stop(subghz->view_dispatcher);
            return true;
        }
    }

    return false;
}

void subghz_scene_fiat_v1_key_method_on_exit(void* context) {
    SubGhz* subghz = context;
    submenu_reset(subghz->submenu);
    widget_reset(subghz->widget);
}
