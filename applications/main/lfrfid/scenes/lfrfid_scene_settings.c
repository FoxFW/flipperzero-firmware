#include "../lfrfid_i.h"

static const char* const lfrfid_scene_settings_state_text[] = {"OFF", "ON"};

static const char* const lfrfid_scene_settings_label[LFRFIDWriteTargetMax] = {
    [LFRFIDWriteTargetT5577] = "Write T5577",
    [LFRFIDWriteTargetEM4305] = "Write EM4305",
    [LFRFIDWriteTargetHitagMicro8265] = "Write 8265",
    [LFRFIDWriteTargetHitagMicro8210] = "Write 8210",
    [LFRFIDWriteTargetHitagMicroH55] = "Write H5.5",
    [LFRFIDWriteTargetHitagS8268] = "Write ID82xx",
};

static void lfrfid_scene_settings_change_callback(VariableItem* item) {
    LfRfid* app = variable_item_get_context(item);
    const uint32_t target =
        variable_item_list_get_selected_item_index(app->variable_item_list);
    const uint8_t on = variable_item_get_current_value_index(item);
    uint32_t mask = scene_manager_get_scene_state(app->scene_manager, LfRfidSceneSettings);

    if(on) {
        mask |= LFRFID_WRITE_TARGET_BIT(target);
    } else {
        mask &= ~LFRFID_WRITE_TARGET_BIT(target);
    }
    scene_manager_set_scene_state(app->scene_manager, LfRfidSceneSettings, mask);
    variable_item_set_current_value_text(item, lfrfid_scene_settings_state_text[on]);
}

void lfrfid_scene_settings_on_enter(void* context) {
    LfRfid* app = context;
    VariableItemList* list = app->variable_item_list;
    const uint32_t mask = lfrfid_settings_get_write_targets();
    scene_manager_set_scene_state(app->scene_manager, LfRfidSceneSettings, mask);

    for(LFRFIDWriteTarget target = 0; target < LFRFIDWriteTargetMax; target++) {
        const uint8_t on = (mask & LFRFID_WRITE_TARGET_BIT(target)) ? 1 : 0;
        VariableItem* item = variable_item_list_add(
            list,
            lfrfid_scene_settings_label[target],
            2,
            lfrfid_scene_settings_change_callback,
            app);
        variable_item_set_current_value_index(item, on);
        variable_item_set_current_value_text(item, lfrfid_scene_settings_state_text[on]);
    }

    variable_item_list_set_selected_item(list, 0);
    view_dispatcher_switch_to_view(app->view_dispatcher, LfRfidViewVariableItemList);
}

bool lfrfid_scene_settings_on_event(void* context, SceneManagerEvent event) {
    UNUSED(context);
    UNUSED(event);
    return false;
}

void lfrfid_scene_settings_on_exit(void* context) {
    LfRfid* app = context;
    const uint32_t mask = scene_manager_get_scene_state(app->scene_manager, LfRfidSceneSettings);

    if(mask != lfrfid_settings_get_write_targets()) lfrfid_settings_set_write_targets(mask);
    variable_item_list_reset(app->variable_item_list);
}
