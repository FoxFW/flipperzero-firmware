#include "../ibutton_i.h"
#include "../plugins/settings/ibutton_settings_plugin.h"

#include <flipper_application/plugins/plugin_manager.h>
#include <loader/firmware_api/firmware_api.h>

#define TAG "IButtonSettings"

#define IBUTTON_SETTINGS_PLUGIN_PATH APP_ASSETS_PATH("plugins/ibutton_settings.fal")

static PluginManager* settings_plugin_manager;
static const iButtonSettingsPlugin* settings_plugin;

static void ibutton_scene_settings_enter_callback_none(void* context, uint32_t index) {
    UNUSED(context);
    UNUSED(index);
}

void ibutton_scene_settings_write_targets_on_enter(void* context) {
    iButton* ibutton = context;

    view_dispatcher_switch_to_view(ibutton->view_dispatcher, iButtonViewLoading);

    settings_plugin = NULL;
    settings_plugin_manager = plugin_manager_alloc(
        IBUTTON_SETTINGS_PLUGIN_APP_ID,
        IBUTTON_SETTINGS_PLUGIN_API_VERSION,
        firmware_api_interface);

    PluginManagerError error =
        plugin_manager_load_single(settings_plugin_manager, IBUTTON_SETTINGS_PLUGIN_PATH);
    if(error == PluginManagerErrorNone) {
        settings_plugin = plugin_manager_get_ep(settings_plugin_manager, 0);
        if(settings_plugin && !settings_plugin->write_targets) {
            FURI_LOG_E(TAG, "%s loaded but carries no page", IBUTTON_SETTINGS_PLUGIN_PATH);
            settings_plugin = NULL;
        }
    }

    if(settings_plugin) {
        if(!ibutton->variable_item_list) {
            ibutton->variable_item_list = variable_item_list_alloc();
            view_dispatcher_add_view(
                ibutton->view_dispatcher,
                iButtonViewVariableItemList,
                variable_item_list_get_view(ibutton->variable_item_list));
        }

        settings_plugin->write_targets->on_enter(ibutton->variable_item_list);
        view_dispatcher_switch_to_view(ibutton->view_dispatcher, iButtonViewVariableItemList);
        return;
    }

    FURI_LOG_E(TAG, "Failed to load %s (error %d)", IBUTTON_SETTINGS_PLUGIN_PATH, error);
    plugin_manager_free(settings_plugin_manager);
    settings_plugin_manager = NULL;

    popup_reset(ibutton->popup);
    popup_set_header(ibutton->popup, "Error", 64, 3, AlignCenter, AlignTop);
    popup_set_text(
        ibutton->popup,
        "Settings page missing.\nUpdate the SD resources",
        64,
        36,
        AlignCenter,
        AlignCenter);
    view_dispatcher_switch_to_view(ibutton->view_dispatcher, iButtonViewPopup);
}

bool ibutton_scene_settings_write_targets_on_event(void* context, SceneManagerEvent event) {
    iButton* ibutton = context;

    if(event.type == SceneManagerEventTypeBack && settings_plugin) {
        if(!settings_plugin->write_targets->on_save()) {
            dialog_message_show_storage_error(ibutton->dialogs, "Cannot save\nsettings");
        }
        settings_plugin = NULL;
    }

    return false;
}

void ibutton_scene_settings_write_targets_on_exit(void* context) {
    iButton* ibutton = context;

    settings_plugin = NULL;

    if(ibutton->variable_item_list) {
        variable_item_list_reset(ibutton->variable_item_list);
        variable_item_list_set_enter_callback(
            ibutton->variable_item_list, ibutton_scene_settings_enter_callback_none, ibutton);
        variable_item_list_set_selected_item(ibutton->variable_item_list, 0);
    }

    if(settings_plugin_manager) {
        plugin_manager_free(settings_plugin_manager);
        settings_plugin_manager = NULL;
    }

    popup_reset(ibutton->popup);
}
