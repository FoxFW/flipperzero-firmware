#pragma once

#include <gui/view.h>
#include "../helpers/subghz_types.h"
#include "../helpers/subghz_custom_event.h"

typedef struct SubGhzViewReceiver SubGhzViewReceiver;

typedef void (*SubGhzViewReceiverCallback)(SubGhzCustomEvent event, void* context);

typedef void (*SubGhzViewReceiverItemCallback)(
    void* context,
    uint16_t idx,
    FuriString* name,
    FuriString* time,
    uint8_t* type);

typedef bool (*SubGhzViewReceiverSavedCallback)(void* context, uint16_t idx);
typedef bool (*SubGhzViewReceiverCanSaveAllCallback)(void* context);

void subghz_view_receiver_set_mode(
    SubGhzViewReceiver* subghz_receiver,
    SubGhzViewReceiverMode mode);

void subghz_receiver_rssi(SubGhzViewReceiver* instance, float rssi);

void subghz_view_receiver_set_lock(SubGhzViewReceiver* subghz_receiver, bool keyboard);

void subghz_view_receiver_set_wave_line(SubGhzViewReceiver* subghz_receiver, bool line);

void subghz_receiver_rssi_ext(SubGhzViewReceiver* instance, float rssi);

void subghz_view_receiver_set_dual(SubGhzViewReceiver* subghz_receiver, bool dual);

void subghz_view_receiver_set_dual_dashboard(SubGhzViewReceiver* subghz_receiver, bool dashboard);
void subghz_view_receiver_set_dual_paused(SubGhzViewReceiver* subghz_receiver, bool paused);
void subghz_view_receiver_flash_history(SubGhzViewReceiver* subghz_receiver, uint16_t added);
void subghz_view_receiver_dual_refresh_rows(SubGhzViewReceiver* subghz_receiver);

void subghz_view_receiver_set_dual_info(
    SubGhzViewReceiver* subghz_receiver,
    const char* int_str,
    const char* ext_str);

void subghz_view_receiver_set_callback(
    SubGhzViewReceiver* subghz_receiver,
    SubGhzViewReceiverCallback callback,
    void* context);

SubGhzViewReceiver* subghz_view_receiver_alloc(void);

void subghz_view_receiver_free(SubGhzViewReceiver* subghz_receiver);

View* subghz_view_receiver_get_view(SubGhzViewReceiver* subghz_receiver);

void subghz_view_receiver_add_data_statusbar(
    SubGhzViewReceiver* subghz_receiver,
    const char* frequency_str,
    const char* preset_str,
    const char* history_stat_str,
    bool hopping_enabled,
    bool bin_raw_enabled);

void subghz_view_receiver_set_radio_device_type(
    SubGhzViewReceiver* subghz_receiver,
    SubGhzRadioDeviceType device_type);

void subghz_view_receiver_add_data_progress(
    SubGhzViewReceiver* subghz_receiver,
    const char* progress_str);

void subghz_view_receiver_set_item_callback(
    SubGhzViewReceiver* subghz_receiver,
    SubGhzViewReceiverItemCallback callback,
    void* context);

void subghz_view_receiver_set_saved_callback(
    SubGhzViewReceiver* subghz_receiver,
    SubGhzViewReceiverSavedCallback saved_callback,
    SubGhzViewReceiverCanSaveAllCallback can_save_all_callback,
    void* context);

void subghz_view_receiver_add_item_to_menu(SubGhzViewReceiver* subghz_receiver);
void subghz_view_receiver_set_history_item_count(
    SubGhzViewReceiver* subghz_receiver, uint16_t count);

uint16_t subghz_view_receiver_get_idx_menu(SubGhzViewReceiver* subghz_receiver);

void subghz_view_receiver_set_idx_menu(SubGhzViewReceiver* subghz_receiver, uint16_t idx);

void subghz_view_receiver_delete_item(SubGhzViewReceiver* subghz_receiver, uint16_t idx);

void subghz_view_receiver_flash_item(SubGhzViewReceiver* subghz_receiver, uint16_t idx);

void subghz_view_receiver_enable_draw_callback(SubGhzViewReceiver* subghz_receiver);

void subghz_view_receiver_disable_draw_callback(SubGhzViewReceiver* subghz_receiver);

void subghz_view_receiver_exit(void* context);
