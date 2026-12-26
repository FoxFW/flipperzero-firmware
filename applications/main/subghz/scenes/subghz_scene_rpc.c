#include "../subghz_i.h"

#include <lib/subghz/blocks/custom_btn.h>
#include <lib/subghz/blocks/generic.h>
#include "applications/main/subghz/helpers/subghz_txrx_i.h"

typedef enum {
    SubGhzRpcStateIdle,
    SubGhzRpcStateLoaded,
    SubGhzRpcStateTx,
} SubGhzRpcState;

void subghz_scene_rpc_on_enter(void* context) {
    SubGhz* subghz = context;
    scene_manager_set_scene_state(subghz->scene_manager, SubGhzSceneRpc, SubGhzRpcStateIdle);
}

static void subghz_format_file_name_tmp(SubGhz* subghz) {
    FuriString* file_name;
    file_name = furi_string_alloc();
    path_extract_filename(subghz->file_path, file_name, true);
    snprintf(
        subghz->file_name_tmp, SUBGHZ_MAX_LEN_NAME, "loaded\n%s", furi_string_get_cstr(file_name));
    furi_string_free(file_name);
}

static void subghz_scene_rpc_confirm(SubGhz* subghz, bool result) {
    if(subghz->rpc_ctx) rpc_system_app_confirm(subghz->rpc_ctx, result);
}

static void subghz_scene_rpc_error(SubGhz* subghz, uint32_t code, const char* text) {
    if(!subghz->rpc_ctx) return;
    rpc_system_app_set_error_code(subghz->rpc_ctx, code);
    rpc_system_app_set_error_text(subghz->rpc_ctx, text);
}

static void subghz_scene_rpc_emulation_show(SubGhz* subghz) {
    Popup* popup = subghz->popup;

    subghz_format_file_name_tmp(subghz);
    popup_set_header(popup, "Sub-GHz", 89, 42, AlignCenter, AlignBottom);

    popup_set_text(popup, subghz->file_name_tmp, 89, 44, AlignCenter, AlignTop);

    view_dispatcher_switch_to_view(subghz->view_dispatcher, SubGhzViewIdPopup);

    notification_message(subghz->notifications, &sequence_display_backlight_on);
}

bool subghz_scene_rpc_on_event(void* context, SceneManagerEvent event) {
    SubGhz* subghz = context;
    bool consumed = false;
    SubGhzRpcState state = scene_manager_get_scene_state(subghz->scene_manager, SubGhzSceneRpc);

    if(event.type == SceneManagerEventTypeCustom) {
        consumed = true;
        if(event.event == SubGhzCustomEventSceneExit) {
            scene_manager_stop(subghz->scene_manager);
            view_dispatcher_stop(subghz->view_dispatcher);
            subghz_scene_rpc_confirm(subghz, true);
        } else if(event.event == SubGhzCustomEventSceneRpcSessionClose) {
            scene_manager_stop(subghz->scene_manager);
            view_dispatcher_stop(subghz->view_dispatcher);
        } else if(
            event.event == SubGhzCustomEventSceneRpcButtonPress ||
            event.event == SubGhzCustomEventSceneRpcButtonPressRelease) {
            bool result = false;
            if(state == SubGhzRpcStateLoaded) {

                subghz_block_generic_global.endless_tx =
                    (event.event == SubGhzCustomEventSceneRpcButtonPress);
                switch(
                    subghz_txrx_tx_start(subghz->txrx, subghz_txrx_get_fff_data(subghz->txrx))) {
                case SubGhzTxRxStartTxStateErrorOnlyRx:
                    subghz_block_generic_global.endless_tx = false;
                    subghz_scene_rpc_error(
                        subghz,
                        RpcAppSystemErrorCodeRegionLock,
                        "Transmission on this frequency is restricted in your settings");
                    break;
                case SubGhzTxRxStartTxStateErrorParserOthers:
                    subghz_block_generic_global.endless_tx = false;
                    subghz_scene_rpc_error(
                        subghz,
                        RpcAppSystemErrorCodeInternalParse,
                        "Error in protocol parameters description");
                    break;

                default:
                    result = true;
                    subghz_blink_start(subghz);
                    scene_manager_set_scene_state(
                        subghz->scene_manager, SubGhzSceneRpc, SubGhzRpcStateTx);
                    break;
                }
            }
            subghz_scene_rpc_confirm(subghz, result);
        } else if(event.event == SubGhzCustomEventSceneRpcButtonRelease) {
            bool result = false;
            if(state == SubGhzRpcStateTx) {

                subghz_block_generic_global.endless_tx = false;
                result = true;
            } else if(state == SubGhzRpcStateIdle) {
                result = true;
            }
            subghz_scene_rpc_confirm(subghz, result);
        } else if(event.event == SubGhzCustomEventSceneRpcLoad) {
            bool result = false;
            if(state == SubGhzRpcStateIdle) {
                if(subghz_key_load(subghz, furi_string_get_cstr(subghz->file_path), false)) {
                    subghz_scene_rpc_emulation_show(subghz);
                    scene_manager_set_scene_state(
                        subghz->scene_manager, SubGhzSceneRpc, SubGhzRpcStateLoaded);
                    result = true;
                } else {
                    subghz_scene_rpc_error(
                        subghz, RpcAppSystemErrorCodeParseFile, "Cannot parse file");
                }
            }
            subghz_scene_rpc_confirm(subghz, result);
        }
    } else if(event.type == SceneManagerEventTypeTick) {
        if(state == SubGhzRpcStateTx &&
           subghz_devices_is_async_complete_tx(subghz->txrx->radio_device)) {
            bool restarted = false;
            if(subghz_block_generic_global.endless_tx &&
               subghz_get_load_type_file(subghz) == SubGhzLoadTypeFileRaw) {
                restarted =
                    subghz_txrx_tx_start(subghz->txrx, subghz_txrx_get_fff_data(subghz->txrx)) ==
                    SubGhzTxRxStartTxStateOk;
            }
            if(!restarted) {
                subghz_block_generic_global.endless_tx = false;
                subghz_txrx_stop(subghz->txrx);
                subghz_blink_stop(subghz);
                scene_manager_set_scene_state(
                    subghz->scene_manager, SubGhzSceneRpc, SubGhzRpcStateIdle);
            }
        }
    }
    return consumed;
}

void subghz_scene_rpc_on_exit(void* context) {
    SubGhz* subghz = context;

    SubGhzRpcState state = scene_manager_get_scene_state(subghz->scene_manager, SubGhzSceneRpc);
    subghz_block_generic_global.endless_tx = false;
    if(state == SubGhzRpcStateTx) {
        subghz_txrx_stop(subghz->txrx);
        subghz_blink_stop(subghz);
    }

    Popup* popup = subghz->popup;

    popup_set_header(popup, NULL, 0, 0, AlignCenter, AlignBottom);
    popup_set_text(popup, NULL, 0, 0, AlignCenter, AlignTop);
    popup_set_icon(popup, 0, 0, NULL);

    subghz_txrx_reset_dynamic_and_custom_btns(subghz->txrx);
}
