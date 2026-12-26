#pragma once

#include <gui/modules/variable_item_list.h>

#ifdef __cplusplus
extern "C" {
#endif

#define IBUTTON_SETTINGS_PLUGIN_APP_ID "IButtonSettingsPlugin"

#define IBUTTON_SETTINGS_PLUGIN_API_VERSION 1

typedef struct {
    void (*on_enter)(VariableItemList* list);

    bool (*on_save)(void);
} iButtonSettingsPluginPage;

typedef struct {
    const iButtonSettingsPluginPage* write_targets;
} iButtonSettingsPlugin;

#ifdef __cplusplus
}
#endif
