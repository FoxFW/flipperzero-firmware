#include "../subghz_i.h"
#include "../views/subghz_read_raw.h"
#include <lib/subghz/protocols/raw.h>
#include <toolbox/path.h>
#include <stdlib.h>
#include <string.h>
#include "../helpers/subghz_lowram_guard.h"

#define RAW_FILE_NAME "RAW_"
#define TAG           "SubGhzSceneReadRAW"

#define SUBGHZ_AUTO_START_COUNTDOWN_SEC 3
static uint8_t s_start_countdown_sec = 0;
static uint8_t s_start_subtick = 0;
static bool s_start_countdown_fired = false;

static bool s_start_cancelled = false;

#define SUBGHZ_RR_RSSI_MARGIN_DB 3.0f
#define SUBGHZ_RR_GATE_LO (-78.0f)
#define SUBGHZ_RR_GATE_HI (-68.0f)
#define SUBGHZ_RR_FLOOR_ATTACK 0.25f
#define SUBGHZ_RR_FLOOR_DECAY 0.02f
static float s_rr_floor = -75.0f;

bool subghz_scene_read_raw_update_filename(SubGhz* subghz) {
    bool ret = false;

    FuriString* temp_str = furi_string_alloc();
    do {
        FlipperFormat* fff_data = subghz_txrx_get_fff_data(subghz->txrx);
        if(!flipper_format_rewind(fff_data)) {
            FURI_LOG_E(TAG, "Rewind error");
            break;
        }

        if(!flipper_format_read_string(fff_data, "File_name", temp_str)) {
            FURI_LOG_E(TAG, "Missing File_name");
            break;
        }

        furi_string_set(subghz->file_path, temp_str);

        ret = true;
    } while(false);

    furi_string_free(temp_str);
    return ret;
}

static void subghz_scene_read_raw_update_statusbar(void* context) {
    furi_assert(context);
    SubGhz* subghz = context;

    FuriString* frequency_str = furi_string_alloc();
    FuriString* modulation_str = furi_string_alloc();

#ifdef SUBGHZ_EXT_PRESET_NAME
    subghz_txrx_get_frequency_and_modulation(subghz->txrx, frequency_str, modulation_str, true);
#else
    subghz_txrx_get_frequency_and_modulation(subghz->txrx, frequency_str, modulation_str, false);
#endif
    subghz_read_raw_add_data_statusbar(
        subghz->subghz_read_raw,
        furi_string_get_cstr(frequency_str),
        furi_string_get_cstr(modulation_str));

    furi_string_free(frequency_str);
    furi_string_free(modulation_str);

    subghz_read_raw_set_radio_device_type(
        subghz->subghz_read_raw, subghz_txrx_radio_device_get(subghz->txrx));
}

void subghz_scene_read_raw_callback(SubGhzCustomEvent event, void* context) {
    furi_assert(context);
    SubGhz* subghz = context;
    view_dispatcher_send_custom_event(subghz->view_dispatcher, event);
}

void subghz_scene_read_raw_callback_end_tx(void* context) {
    furi_assert(context);
    SubGhz* subghz = context;
    view_dispatcher_send_custom_event(
        subghz->view_dispatcher, SubGhzCustomEventViewReadRAWSendStop);
}

typedef struct {
    File*  file;
    uint8_t buf[128];
    size_t len;
    size_t pos;
    bool   eof;
} SubghzRawLineReader;

static bool subghz_raw_lr_read_line(SubghzRawLineReader* lr, FuriString* out) {
    furi_string_reset(out);
    bool any = false;
    while(true) {
        if(lr->pos >= lr->len) {
            if(lr->eof) break;
            lr->len = storage_file_read(lr->file, lr->buf, sizeof(lr->buf));
            lr->pos = 0;
            if(lr->len == 0) {
                lr->eof = true;
                break;
            }
        }
        char c = (char)lr->buf[lr->pos++];
        if(c == '\n') {
            any = true;
            break;
        }
        if(c == '\r') continue;
        furi_string_push_back(out, c);
        any = true;
    }
    return any;
}

static const uint8_t ENVELOPE_ZOOM_WINDOW_PCT[5] = {100, 60, 36, 22, 13};

static void subghz_scene_read_raw_load_envelope_ex(
    SubGhz* subghz, uint8_t zoom_level, uint8_t center_pct, uint64_t* out_total_us) {

    Storage* storage = furi_record_open(RECORD_STORAGE);
    File*    file     = storage_file_alloc(storage);

    uint8_t  preview[100];
    memset(preview, 0, sizeof(preview));
    bool     ok       = false;
    uint64_t total_us = 0;
    if(out_total_us) *out_total_us = 0;

    const char* path = furi_string_get_cstr(subghz->file_path);

    if(storage_file_open(file, path, FSAM_READ, FSOM_OPEN_EXISTING)) {
        SubghzRawLineReader lr = {.file = file, .len = 0, .pos = 0, .eof = false};
        FuriString* line = furi_string_alloc();
        while(subghz_raw_lr_read_line(&lr, line)) {
            const char* s = furi_string_get_cstr(line);
            if(strncmp(s, "RAW_Data:", 9) == 0) {
                const char* p = s + 9;
                char* end;
                while(*p) {
                    long v = strtol(p, &end, 10);
                    if(end == p) {
                        if(*p == '\0') break;
                        p++;
                        continue;
                    }
                    p = end;
                    uint64_t dur = (uint64_t)(v < 0 ? -(int64_t)v : (int64_t)v);
                    total_us += dur;
                }
            }
        }
        furi_string_free(line);
        storage_file_close(file);
    }

    if(total_us > 0) {
        if(out_total_us) *out_total_us = total_us;

        uint64_t base_start = 0;
        uint64_t base_end   = total_us;
        uint64_t base_span = (base_end > base_start) ? (base_end - base_start) : 1;

        uint64_t disp_start = base_start;
        uint64_t disp_end   = base_end;
        if(zoom_level > 0 && zoom_level < 5) {
            uint64_t window_span = (base_span * ENVELOPE_ZOOM_WINDOW_PCT[zoom_level]) / 100;
            if(window_span < 1) window_span = 1;
            uint64_t center = base_start + ((uint64_t)center_pct * base_span) / 100;
            uint64_t half   = window_span / 2;
            disp_start = (center > half) ? (center - half) : base_start;
            if(disp_start < base_start) disp_start = base_start;
            disp_end = disp_start + window_span;
            if(disp_end > base_end) {
                disp_end   = base_end;
                disp_start = (base_end > window_span) ? (base_end - window_span) : base_start;
                if(disp_start < base_start) disp_start = base_start;
            }
        }
        uint64_t disp_span = (disp_end > disp_start) ? (disp_end - disp_start) : 1;

        uint32_t bucket_on_us[100] = {0};
        uint64_t current_us        = 0;
        if(storage_file_open(file, path, FSAM_READ, FSOM_OPEN_EXISTING)) {
            SubghzRawLineReader lr = {.file = file, .len = 0, .pos = 0, .eof = false};
            FuriString* line = furi_string_alloc();
            while(subghz_raw_lr_read_line(&lr, line)) {
                const char* s = furi_string_get_cstr(line);
                if(strncmp(s, "RAW_Data:", 9) != 0) continue;
                const char* p = s + 9;
                char* end;
                while(*p) {
                    long v = strtol(p, &end, 10);
                    if(end == p) {
                        if(*p == '\0') break;
                        p++;
                        continue;
                    }
                    p = end;

                    uint64_t dur = (uint64_t)(v < 0 ? -(int64_t)v : (int64_t)v);
                    bool     hi  = (v > 20);
                    uint64_t seg_start = current_us;
                    uint64_t seg_end   = current_us + dur;
                    current_us = seg_end;

                    if(!hi || dur == 0) continue;

                    uint64_t cs = seg_start > disp_start ? seg_start : disp_start;
                    uint64_t ce = seg_end   < disp_end   ? seg_end   : disp_end;
                    if(ce <= cs) continue;

                    uint8_t b0 = (uint8_t)(((cs - disp_start) * 100) / disp_span);
                    uint8_t b1 = (uint8_t)(((ce - disp_start) * 100) / disp_span);
                    if(b1 > 99) b1 = 99;
                    for(uint8_t b = b0; b <= b1; b++) {
                        uint64_t bstart = disp_start + ((uint64_t)b * disp_span / 100);
                        uint64_t bend   = disp_start + ((uint64_t)(b + 1) * disp_span / 100);
                        uint64_t ov_s   = cs > bstart ? cs : bstart;
                        uint64_t ov_e   = ce < bend   ? ce : bend;
                        if(ov_e > ov_s) bucket_on_us[b] += (uint32_t)(ov_e - ov_s);
                    }
                }
            }
            furi_string_free(line);
            storage_file_close(file);

            for(uint8_t b = 0; b < 100; b++) {
                uint64_t bstart = disp_start + ((uint64_t)b * disp_span / 100);
                uint64_t bend   = disp_start + ((uint64_t)(b + 1) * disp_span / 100);
                uint64_t span   = (bend > bstart) ? (bend - bstart) : 1;
                uint32_t inten  = (uint32_t)((uint64_t)bucket_on_us[b] * 255 / span);
                if(bucket_on_us[b] > 0 && inten < 48) inten = 48;
                preview[b] = (uint8_t)(inten > 255 ? 255 : inten);
            }

            ok = true;
        }
    }

    if(file) storage_file_free(file);
    furi_record_close(RECORD_STORAGE);

    subghz_read_raw_set_envelope(
        subghz->subghz_read_raw,
        ok ? preview : NULL,
        (uint32_t)total_us);
}

static void subghz_scene_read_raw_load_envelope(SubGhz* subghz) {
    subghz_scene_read_raw_load_envelope_ex(subghz, 0, 0, NULL);
}

static void subghz_scene_read_raw_load_envelope_zoomed(
    SubGhz* subghz, uint8_t zoom_level, uint8_t center_pct) {
    subghz_scene_read_raw_load_envelope_ex(subghz, zoom_level, center_pct, NULL);
}

void subghz_scene_read_raw_on_enter(void* context) {
    SubGhz* subghz = context;
    FuriString* file_name = furi_string_alloc();

    float threshold_rssi = subghz_threshold_rssi_get(subghz->threshold_rssi);
    switch(subghz_rx_key_state_get(subghz)) {
    case SubGhzRxKeyStateBack:
        subghz_read_raw_set_status(
            subghz->subghz_read_raw, SubGhzReadRAWStatusIDLE, "", threshold_rssi);
        break;
    case SubGhzRxKeyStateRAWLoad:
    case SubGhzRxKeyStateRAWMore:
        path_extract_filename(subghz->file_path, file_name, true);
        subghz_read_raw_set_status(
            subghz->subghz_read_raw,
            SubGhzReadRAWStatusLoadKeyTX,
            furi_string_get_cstr(file_name),
            threshold_rssi);

        subghz_read_raw_set_allow_new(subghz->subghz_read_raw, false);

        {

            subghz_loading_cover_show(subghz, "LOADING");
            uint8_t zoom = (uint8_t)subghz->last_settings->raw_playback_zoom_level;
            subghz_read_raw_set_zoom_level(subghz->subghz_read_raw, zoom);
            if(zoom > 0) {
                subghz_scene_read_raw_load_envelope_zoomed(subghz, zoom, 0);
            } else {
                subghz_scene_read_raw_load_envelope(subghz);
            }
            subghz_loading_cover_hide(subghz);
        }
        break;
    case SubGhzRxKeyStateRAWSave:
        path_extract_filename(subghz->file_path, file_name, true);
        subghz_read_raw_set_status(
            subghz->subghz_read_raw,
            SubGhzReadRAWStatusSaveKey,
            furi_string_get_cstr(file_name),
            threshold_rssi);

        subghz_read_raw_set_allow_new(subghz->subghz_read_raw, true);

        if(!furi_string_empty(subghz->file_path)) {
            subghz_loading_cover_show(subghz, "LOADING");
            uint8_t zoom = (uint8_t)subghz->last_settings->raw_playback_zoom_level;
            subghz_read_raw_set_zoom_level(subghz->subghz_read_raw, zoom);
            if(zoom > 0) {
                subghz_scene_read_raw_load_envelope_zoomed(subghz, zoom, 0);
            } else {
                subghz_scene_read_raw_load_envelope(subghz);
            }
            subghz_loading_cover_hide(subghz);
        }
        break;
    default:
        subghz_read_raw_set_status(
            subghz->subghz_read_raw, SubGhzReadRAWStatusStart, "", threshold_rssi);
        s_start_countdown_sec = SUBGHZ_AUTO_START_COUNTDOWN_SEC;
        s_start_subtick = 0;
        s_start_countdown_fired = false;
        s_start_cancelled = false;
        subghz_read_raw_set_start_countdown(subghz->subghz_read_raw, s_start_countdown_sec);
        break;
    }

    if((subghz_rx_key_state_get(subghz) != SubGhzRxKeyStateBack) &&
       (subghz_rx_key_state_get(subghz) != SubGhzRxKeyStateRAWLoad)) {
        subghz_rx_key_state_set(subghz, SubGhzRxKeyStateIDLE);

        if(furi_string_empty(file_name)) {
            subghz_txrx_set_preset_internal(
                subghz->txrx,
                subghz->last_settings->frequency,
                subghz->last_settings->preset_index,
                subghz->last_settings->tx_power);
        }
    }
    subghz_scene_read_raw_update_statusbar(subghz);

    subghz_read_raw_set_callback(subghz->subghz_read_raw, subghz_scene_read_raw_callback, subghz);

    subghz_read_raw_set_viz_mode(
        subghz->subghz_read_raw,
        (SubGhzReadRawVizMode)subghz->last_settings->visualizer_display_mode);

    furi_check(subghz_txrx_load_decoder_by_name_protocol(subghz->txrx, SUBGHZ_PROTOCOL_RAW_NAME));

    subghz_txrx_receiver_set_filter(subghz->txrx, SubGhzProtocolFlag_RAW);
    furi_string_free(file_name);

    view_dispatcher_switch_to_view(subghz->view_dispatcher, SubGhzViewIdReadRAW);
}

bool subghz_scene_read_raw_on_event(void* context, SceneManagerEvent event) {
    SubGhz* subghz = context;
    bool consumed = false;
    SubGhzProtocolDecoderRAW* decoder_raw =
        (SubGhzProtocolDecoderRAW*)subghz_txrx_get_decoder(subghz->txrx);
    if(event.type == SceneManagerEventTypeCustom) {
        switch(event.event) {
        case SubGhzCustomEventViewReadRAWBack:

            if(subghz_read_raw_get_status(subghz->subghz_read_raw) == SubGhzReadRAWStatusStart &&
               s_start_countdown_sec > 0) {

                s_start_countdown_sec = 0;
                s_start_cancelled = true;
                subghz_read_raw_set_start_countdown(subghz->subghz_read_raw, 0);
                consumed = true;
                break;
            }

            subghz_txrx_stop(subghz->txrx);

            subghz_protocol_raw_save_to_file_stop(decoder_raw);
            subghz->state_notifications = SubGhzNotificationStateIDLE;

            if((subghz_rx_key_state_get(subghz) == SubGhzRxKeyStateAddKey) ||
               (subghz_rx_key_state_get(subghz) == SubGhzRxKeyStateBack)) {
                subghz_rx_key_state_set(subghz, SubGhzRxKeyStateExit);
                if(subghz_scene_read_raw_update_filename(subghz)) {
                    furi_string_set(subghz->file_path_tmp, subghz->file_path);
                } else {
                    furi_string_reset(subghz->file_path_tmp);
                }
                scene_manager_next_scene(subghz->scene_manager, SubGhzSceneNeedSaving);
            } else {

                if(subghz->raw_send_only) {
                    subghz_txrx_set_default_preset(subghz->txrx, 0);
                } else {
                    subghz_txrx_set_default_preset(subghz->txrx, subghz->last_settings->frequency);
                }
                if(!scene_manager_search_and_switch_to_previous_scene(
                       subghz->scene_manager, SubGhzSceneSaved)) {
                    if(!scene_manager_search_and_switch_to_previous_scene(
                           subghz->scene_manager, SubGhzSceneStart)) {
                        scene_manager_stop(subghz->scene_manager);
                        view_dispatcher_stop(subghz->view_dispatcher);
                    }
                }
            }
            consumed = true;
            break;

        case SubGhzCustomEventViewReadRAWTXPause:

            subghz_txrx_stop(subghz->txrx);
            subghz->state_notifications = SubGhzNotificationStateIDLE;
            notification_message(subghz->notifications, &sequence_reset_rgb);
            consumed = true;
            break;

        case SubGhzCustomEventViewReadRAWTXResume: {

            FlipperFormat* fff = subghz_txrx_get_fff_data(subghz->txrx);
            if(fff) {
                flipper_format_rewind(fff);
                if(subghz_tx_start(subghz, fff)) {
                    subghz->state_notifications = SubGhzNotificationStateTx;
                }
            }
            consumed = true;
            break;
        }

        case SubGhzCustomEventViewReadRAWZoomIn:
        case SubGhzCustomEventViewReadRAWZoomOut: {

            uint8_t zoom = subghz_read_raw_get_zoom_level(subghz->subghz_read_raw);
            uint8_t center = subghz_read_raw_get_seek_pct(subghz->subghz_read_raw);
            if(zoom > 0) {
                subghz_scene_read_raw_load_envelope_zoomed(subghz, zoom, center);
            } else {
                subghz_scene_read_raw_load_envelope(subghz);
            }
            subghz->last_settings->raw_playback_zoom_level = zoom;
            subghz_last_settings_save(subghz->last_settings);
            consumed = true;
            break;
        }

        case SubGhzCustomEventViewReadRAWTXRXStop:
            subghz_txrx_stop(subghz->txrx);
            subghz->state_notifications = SubGhzNotificationStateIDLE;
            consumed = true;
            break;

        case SubGhzCustomEventViewReadRAWConfig:
            scene_manager_set_scene_state(
                subghz->scene_manager, SubGhzSceneReadRAW, SubGhzCustomEventManagerSet);
            scene_manager_next_scene(subghz->scene_manager, SubGhzSceneReceiverConfig);
            consumed = true;
            break;

        case SubGhzCustomEventViewReadRAWErase:
            if((subghz_rx_key_state_get(subghz) == SubGhzRxKeyStateAddKey) ||
               (subghz_rx_key_state_get(subghz) == SubGhzRxKeyStateBack)) {
                if(subghz_scene_read_raw_update_filename(subghz)) {
                    furi_string_set(subghz->file_path_tmp, subghz->file_path);
                    subghz_delete_file(subghz);
                }
            }
            subghz_rx_key_state_set(subghz, SubGhzRxKeyStateIDLE);
            notification_message(subghz->notifications, &sequence_reset_rgb);

            s_start_countdown_sec = SUBGHZ_AUTO_START_COUNTDOWN_SEC;
            s_start_subtick = 0;
            s_start_countdown_fired = false;
            s_start_cancelled = false;
            subghz_read_raw_set_start_countdown(subghz->subghz_read_raw, s_start_countdown_sec);
            consumed = true;
            break;

        case SubGhzCustomEventViewReadRAWMore:
            if(subghz_file_available(subghz)) {
                if(subghz_scene_read_raw_update_filename(subghz)) {
                    scene_manager_set_scene_state(
                        subghz->scene_manager, SubGhzSceneReadRAW, SubGhzCustomEventManagerSet);
                    if(subghz_rx_key_state_get(subghz) != SubGhzRxKeyStateRAWLoad) {
                        subghz_rx_key_state_set(subghz, SubGhzRxKeyStateRAWMore);
                    }
                    scene_manager_next_scene(subghz->scene_manager, SubGhzSceneMoreRAW);
                    consumed = true;
                } else {
                    furi_crash("SubGhz: RAW file name update error.");
                }
            } else {
                if(!scene_manager_search_and_switch_to_previous_scene(
                       subghz->scene_manager, SubGhzSceneStart)) {
                    scene_manager_stop(subghz->scene_manager);
                    view_dispatcher_stop(subghz->view_dispatcher);
                }
            }
            break;

        case SubGhzCustomEventViewReadRAWSendStart:

            if(subghz_file_available(subghz) && subghz_scene_read_raw_update_filename(subghz)) {

                subghz->state_notifications = SubGhzNotificationStateIDLE;
                if(!subghz_tx_start(subghz, subghz_txrx_get_fff_data(subghz->txrx))) {
                    subghz_rx_key_state_set(subghz, SubGhzRxKeyStateBack);
                    subghz_read_raw_set_status(
                        subghz->subghz_read_raw,
                        SubGhzReadRAWStatusIDLE,
                        "",
                        subghz_threshold_rssi_get(subghz->threshold_rssi));
                } else {
                    subghz_txrx_set_raw_file_encoder_worker_callback_end(
                        subghz->txrx, subghz_scene_read_raw_callback_end_tx, subghz);
                    subghz->state_notifications = SubGhzNotificationStateTx;
                }
            } else {
                if(!scene_manager_search_and_switch_to_previous_scene(
                       subghz->scene_manager, SubGhzSceneStart)) {
                    scene_manager_stop(subghz->scene_manager);
                    view_dispatcher_stop(subghz->view_dispatcher);
                }
            }
            consumed = true;
            break;

        case SubGhzCustomEventViewReadRAWSendStop:
            subghz->state_notifications = SubGhzNotificationStateIDLE;
            subghz_txrx_stop(subghz->txrx);
            subghz_read_raw_stop_send(subghz->subghz_read_raw);
            consumed = true;
            break;

        case SubGhzCustomEventViewReadRAWIDLE:
            subghz_txrx_stop(subghz->txrx);
            size_t spl_count = subghz_protocol_raw_get_sample_write(decoder_raw);

            subghz_protocol_raw_save_to_file_stop(decoder_raw);

            FuriString* temp_str = furi_string_alloc();
            furi_string_printf(
                temp_str,
                "%s/%s%s",
                SUBGHZ_RAW_FOLDER,
                RAW_FILE_NAME,
                SUBGHZ_APP_FILENAME_EXTENSION);

            subghz_protocol_raw_gen_fff_data(
                subghz_txrx_get_fff_data(subghz->txrx),
                furi_string_get_cstr(temp_str),
                subghz_txrx_radio_device_get_name(subghz->txrx));

            furi_string_set(subghz->file_path, temp_str);
            furi_string_free(temp_str);

            subghz_scene_read_raw_load_envelope(subghz);

            if(spl_count > 0) {
                notification_message(subghz->notifications, &sequence_set_green_255);
            } else {
                notification_message(subghz->notifications, &sequence_reset_rgb);
            }

            subghz->state_notifications = SubGhzNotificationStateIDLE;
            subghz_rx_key_state_set(subghz, SubGhzRxKeyStateAddKey);

            consumed = true;
            break;

        case SubGhzCustomEventViewReadRAWREC:
            if(subghz_rx_key_state_get(subghz) != SubGhzRxKeyStateIDLE) {
                scene_manager_next_scene(subghz->scene_manager, SubGhzSceneNeedSaving);
            } else {
                SubGhzRadioPreset preset = subghz_txrx_get_preset(subghz->txrx);
                if(subghz_protocol_raw_save_to_file_init(decoder_raw, RAW_FILE_NAME, &preset)) {
                    if(subghz->last_settings->readraw_rssi_adaptive ||
                       subghz_threshold_rssi_get(subghz->threshold_rssi) > SUBGHZ_RAW_THRESHOLD_MIN + 0.5f) {
                        subghz_protocol_raw_save_to_file_pause(decoder_raw, true);
                    }
                    subghz_txrx_rx_start(subghz->txrx);
                    subghz->state_notifications = SubGhzNotificationStateRx;

                    subghz_rx_key_state_set(subghz, SubGhzRxKeyStateAddKey);
                } else {
                    furi_string_set(subghz->error_str, "Function requires\nan SD card.");
                    scene_manager_next_scene(subghz->scene_manager, SubGhzSceneShowError);
                }
            }
            consumed = true;
            break;

        case SubGhzCustomEventViewReadRAWSave:
            if(subghz_file_available(subghz) && subghz_scene_read_raw_update_filename(subghz)) {
                scene_manager_set_scene_state(
                    subghz->scene_manager, SubGhzSceneReadRAW, SubGhzCustomEventManagerSetRAW);
                subghz_rx_key_state_set(subghz, SubGhzRxKeyStateBack);
                scene_manager_next_scene(subghz->scene_manager, SubGhzSceneSaveName);
            } else {
                if(!scene_manager_search_and_switch_to_previous_scene(
                       subghz->scene_manager, SubGhzSceneStart)) {
                    scene_manager_stop(subghz->scene_manager);
                    view_dispatcher_stop(subghz->view_dispatcher);
                }
            }
            consumed = true;
            break;

        default:
            break;
        }
    } else if(event.type == SceneManagerEventTypeTick) {
        switch(subghz->state_notifications) {
        case SubGhzNotificationStateRx:
            notification_message(subghz->notifications, &sequence_blink_cyan_10);
            subghz_read_raw_recording_tick(subghz->subghz_read_raw);

            subghz_read_raw_update_sample_write(
                subghz->subghz_read_raw, subghz_protocol_raw_get_sample_write(decoder_raw));

            float rr_raw = subghz_txrx_radio_device_get_rssi(subghz->txrx);
            if(subghz->last_settings->readraw_rssi_adaptive) {
                float gate = s_rr_floor + SUBGHZ_RR_RSSI_MARGIN_DB;
                if(gate < SUBGHZ_RR_GATE_LO) gate = SUBGHZ_RR_GATE_LO;
                if(gate > SUBGHZ_RR_GATE_HI) gate = SUBGHZ_RR_GATE_HI;
                subghz_threshold_rssi_set(subghz->threshold_rssi, gate);
                if(rr_raw < gate) {
                    if(rr_raw > s_rr_floor) {
                        s_rr_floor += (rr_raw - s_rr_floor) * SUBGHZ_RR_FLOOR_ATTACK;
                    } else {
                        s_rr_floor -= SUBGHZ_RR_FLOOR_DECAY;
                    }
                }
            }
            SubGhzThresholdRssiData ret_rssi =
                subghz_threshold_get_rssi_data(subghz->threshold_rssi, rr_raw);
            subghz_read_raw_add_data_rssi(
                subghz->subghz_read_raw, ret_rssi.rssi, true );

            subghz_protocol_raw_save_to_file_pause(decoder_raw, !ret_rssi.is_above);

            break;
        case SubGhzNotificationStateTx:
            notification_message(subghz->notifications, &sequence_blink_magenta_10);
            subghz_read_raw_tick_tx(subghz->subghz_read_raw);

            if(subghz_read_raw_is_playback_overdue(subghz->subghz_read_raw)) {
                view_dispatcher_send_custom_event(
                    subghz->view_dispatcher, SubGhzCustomEventViewReadRAWSendStop);
            }
            break;
        default:

            if(!s_start_countdown_fired && !s_start_cancelled &&
               subghz_read_raw_get_status(subghz->subghz_read_raw) ==
                   SubGhzReadRAWStatusStart) {
                s_start_subtick++;
                if(s_start_subtick >= 10) {
                    s_start_subtick = 0;
                    if(s_start_countdown_sec > 0) {
                        s_start_countdown_sec--;
                        subghz_read_raw_set_start_countdown(
                            subghz->subghz_read_raw, s_start_countdown_sec);
                    }
                    if(s_start_countdown_sec == 0) {
                        s_start_countdown_fired = true;

                        subghz_lowram_mitigate(
                            SUBGHZ_LOWRAM_SOFTLOCK_THRESHOLD +
                            subghz_txrx_receiver_heap_needed(subghz->txrx));

                        subghz_read_raw_set_status(
                            subghz->subghz_read_raw,
                            SubGhzReadRAWStatusREC,
                            "",
                            subghz_threshold_rssi_get(subghz->threshold_rssi));
                        view_dispatcher_send_custom_event(
                            subghz->view_dispatcher, SubGhzCustomEventViewReadRAWREC);
                    }
                }
            }
            break;
        }
    }
    return consumed;
}

void subghz_scene_read_raw_on_exit(void* context) {
    SubGhz* subghz = context;

    subghz_lowram_softlock_release();

    subghz_txrx_stop(subghz->txrx);
    SubGhzProtocolDecoderBase* decoder = subghz_txrx_get_decoder(subghz->txrx);
    if(decoder && strcmp(decoder->protocol->name, SUBGHZ_PROTOCOL_RAW_NAME) == 0) {
        subghz_protocol_raw_save_to_file_stop((SubGhzProtocolDecoderRAW*)decoder);
    }
    subghz->state_notifications = SubGhzNotificationStateIDLE;
    notification_message(subghz->notifications, &sequence_reset_rgb);

    subghz_txrx_receiver_set_filter(subghz->txrx, subghz->filter);

    if(subghz->last_settings->readraw_rssi_adaptive) {
        subghz_threshold_rssi_set(subghz->threshold_rssi, subghz->last_settings->rssi);
    }
    s_rr_floor = -75.0f;
}
