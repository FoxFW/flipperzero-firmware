#include "rolljam_scene.h"
#include "../helpers/rolljam_cc1101_ext.h"
#include "../helpers/rolljam_receiver.h"

static void rolljam_phase3_send_cb(GuiButtonType type, InputType input, void* context) {
    RollJamApp* app = context;
    if(type == GuiButtonTypeCenter && input == InputTypeShort) {
        view_dispatcher_send_custom_event(app->view_dispatcher, RollJamEventPhase3Send);
    }
}

void rolljam_scene_attack_phase3_on_enter(void* context) {
    RollJamApp* app = context;

    widget_reset(app->widget);
    widget_add_string_element(
        app->widget, 64, 2, AlignCenter, AlignTop,
        FontPrimary, "PHASE 3 / 4");
    widget_add_string_element(
        app->widget, 64, 20, AlignCenter, AlignTop,
        FontSecondary, "2nd code captured.");
    widget_add_string_element(
        app->widget, 64, 34, AlignCenter, AlignTop,
        FontSecondary, "Jammer still ON.");
    widget_add_button_element(
        app->widget, GuiButtonTypeCenter, "Replay 1st", rolljam_phase3_send_cb, app);

    view_dispatcher_switch_to_view(
        app->view_dispatcher, RollJamViewWidget);

    notification_message(app->notification, &sequence_blink_green_100);

    FURI_LOG_I(TAG, "Phase3: awaiting confirmation to replay 1st code");
}

bool rolljam_scene_attack_phase3_on_event(void* context, SceneManagerEvent event) {
    RollJamApp* app = context;

    if(event.type == SceneManagerEventTypeCustom) {
        if(event.event == RollJamEventPhase3Send) {
            widget_reset(app->widget);
            widget_add_string_element(
                app->widget, 64, 2, AlignCenter, AlignTop,
                FontPrimary, "PHASE 3 / 4");
            widget_add_string_element(
                app->widget, 64, 24, AlignCenter, AlignTop,
                FontSecondary, "Stopping jammer...");
            widget_add_string_element(
                app->widget, 64, 38, AlignCenter, AlignTop,
                FontPrimary, "REPLAYING 1st CODE");

            rolljam_jammer_stop(app);
            furi_delay_ms(1000);
            rolljam_transmit_signal(app, &app->signal_first);
            FURI_LOG_I(TAG, "Phase3: 1st code replayed. Keeping 2nd code.");
            notification_message(app->notification, &sequence_success);
            furi_delay_ms(800);

            view_dispatcher_send_custom_event(
                app->view_dispatcher, RollJamEventPhase3Done);
            return true;
        } else if(event.event == RollJamEventPhase3Done) {
            scene_manager_next_scene(
                app->scene_manager, RollJamSceneResult);
            return true;
        }
    } else if(event.type == SceneManagerEventTypeBack) {
        FURI_LOG_I(TAG, "Phase3: cancelled before replay");
        rolljam_jammer_stop(app);
        scene_manager_search_and_switch_to_another_scene(
            app->scene_manager, RollJamSceneMenu);
        return true;
    }
    return false;
}

void rolljam_scene_attack_phase3_on_exit(void* context) {
    RollJamApp* app = context;
    widget_reset(app->widget);
}
