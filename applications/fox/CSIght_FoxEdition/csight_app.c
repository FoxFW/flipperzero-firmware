#include "csight.h"
#include "csight_log.h"
#include "gpio_remap_compat.h"
#include <notification/notification_messages.h>

#define TAG         "CSIght"
#define CONFIG_PATH EXT_PATH("apps_data/csight/config.bin")

typedef struct {
    uint8_t  magic;
    uint8_t  sensitivity;
    uint8_t  display_mode;
    uint8_t  wifi_channel;
    uint8_t  alert_threshold;
    int16_t  mesh_x[3];
    int16_t  mesh_y[3];
    uint8_t  log_enabled;
    uint8_t  pathloss_gamma_x10;
    uint8_t  schedule_start_hour;
    uint8_t  schedule_end_hour;
} CSIghtConfig;

#define CONFIG_MAGIC 0xCC

void csight_config_save(CSIghtApp* app) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    storage_simply_mkdir(storage, EXT_PATH("apps_data/csight"));

    File* file = storage_file_alloc(storage);
    if(storage_file_open(file, CONFIG_PATH, FSAM_WRITE, FSOM_CREATE_ALWAYS)) {
        CSIghtConfig cfg = {
            .magic           = CONFIG_MAGIC,
            .sensitivity     = app->sensitivity,
            .display_mode    = (uint8_t)app->display_mode,
            .wifi_channel    = app->wifi_channel,
            .alert_threshold = app->alert_threshold,
            .mesh_x          = { app->mesh_node_x_cm[1], app->mesh_node_x_cm[2], app->mesh_node_x_cm[3] },
            .mesh_y          = { app->mesh_node_y_cm[1], app->mesh_node_y_cm[2], app->mesh_node_y_cm[3] },
            .log_enabled     = app->log_enabled ? 1 : 0,
            .pathloss_gamma_x10 = app->pathloss_gamma_x10,
            .schedule_start_hour = app->schedule_start_hour,
            .schedule_end_hour   = app->schedule_end_hour,
        };
        storage_file_write(file, &cfg, sizeof(cfg));
    }
    storage_file_close(file);
    storage_file_free(file);
    furi_record_close(RECORD_STORAGE);
}

bool csight_config_load(CSIghtApp* app) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    File* file = storage_file_alloc(storage);
    bool loaded = false;

    if(storage_file_open(file, CONFIG_PATH, FSAM_READ, FSOM_OPEN_EXISTING)) {
        CSIghtConfig cfg;
        if(storage_file_read(file, &cfg, sizeof(cfg)) == sizeof(cfg)
           && cfg.magic == CONFIG_MAGIC) {
            app->sensitivity     = cfg.sensitivity <= 10 ? cfg.sensitivity : 5;
            app->display_mode    = cfg.display_mode <= (uint8_t)DisplayModeHeatmap ?
                                   (DisplayMode)cfg.display_mode : DisplayModeRadar;
            app->wifi_channel    = cfg.wifi_channel;
            app->alert_threshold = cfg.alert_threshold > 0 ? cfg.alert_threshold : 180;

            app->mesh_node_x_cm[0] = 0;
            app->mesh_node_y_cm[0] = 0;
            static const int16_t default_x[3] = { 200, 200, 0 };
            static const int16_t default_y[3] = { 0,   200, 200 };
            for(int n = 0; n < 3; n++) {
                bool unset = (cfg.mesh_x[n] == 0 && cfg.mesh_y[n] == 0);
                app->mesh_node_x_cm[n + 1] = unset ? default_x[n] : cfg.mesh_x[n];
                app->mesh_node_y_cm[n + 1] = unset ? default_y[n] : cfg.mesh_y[n];
            }
            app->log_enabled = (cfg.log_enabled != 0);
            app->pathloss_gamma_x10 = (cfg.pathloss_gamma_x10 >= 10 && cfg.pathloss_gamma_x10 <= 50)
                                      ? cfg.pathloss_gamma_x10 : 20;
            app->schedule_start_hour = (cfg.schedule_start_hour < 24) ? cfg.schedule_start_hour : 0;
            app->schedule_end_hour   = (cfg.schedule_end_hour < 24)   ? cfg.schedule_end_hour   : 0;
            loaded = true;
        }
    }

    if(!loaded) {

        app->sensitivity     = 5;
        app->display_mode    = DisplayModeRadar;
        app->wifi_channel    = 0;
        app->alert_threshold = 180;
        app->log_enabled     = true;
        app->pathloss_gamma_x10 = 20;
        app->schedule_start_hour = 0;
        app->schedule_end_hour   = 0;

        app->mesh_node_x_cm[0] = 0;    app->mesh_node_y_cm[0] = 0;
        app->mesh_node_x_cm[1] = 200;  app->mesh_node_y_cm[1] = 0;
        app->mesh_node_x_cm[2] = 200;  app->mesh_node_y_cm[2] = 200;
        app->mesh_node_x_cm[3] = 0;    app->mesh_node_y_cm[3] = 200;
    }

    storage_file_close(file);
    storage_file_free(file);
    furi_record_close(RECORD_STORAGE);
    return loaded;
}

void csight_add_blip(CSIghtApp* app, uint8_t intensity, uint8_t proximity) {
    int oldest = 0;
    for(int i = 1; i < MAX_BLIPS; i++) {
        if(app->blips[i].age < app->blips[oldest].age) oldest = i;
    }

    uint8_t a  = app->sweep_angle & 63;
    uint8_t ja = (a + (intensity & 3)) & 63;
    int dist   = 2 + ((100 - proximity) * (RADAR_R - 4)) / 100;

    app->blips[oldest].x         = (int8_t)((COS64[ja] * dist) / 59);
    app->blips[oldest].y         = (int8_t)((SIN64[ja] * dist) / 59);
    app->blips[oldest].age       = 255;
    app->blips[oldest].intensity = intensity;
}

void csight_heatmap_add(CSIghtApp* app, int16_t x_cm, int16_t y_cm) {

    int16_t min_x = 0, max_x = 0, min_y = 0, max_y = 0;
    for(int n = 0; n < MESH_MAX_NODES; n++) {
        if(app->mesh_node_x_cm[n] < min_x) min_x = app->mesh_node_x_cm[n];
        if(app->mesh_node_x_cm[n] > max_x) max_x = app->mesh_node_x_cm[n];
        if(app->mesh_node_y_cm[n] < min_y) min_y = app->mesh_node_y_cm[n];
        if(app->mesh_node_y_cm[n] > max_y) max_y = app->mesh_node_y_cm[n];
    }
    int16_t span_x = (max_x - min_x) > 0 ? (max_x - min_x) : 1;
    int16_t span_y = (max_y - min_y) > 0 ? (max_y - min_y) : 1;

    int gx = ((x_cm - min_x) * HEATMAP_GRID) / span_x;
    int gy = ((y_cm - min_y) * HEATMAP_GRID) / span_y;
    if(gx < 0) gx = 0;
    if(gx >= HEATMAP_GRID) gx = HEATMAP_GRID - 1;
    if(gy < 0) gy = 0;
    if(gy >= HEATMAP_GRID) gy = HEATMAP_GRID - 1;

    for(int dy = -1; dy <= 1; dy++) {
        for(int dx = -1; dx <= 1; dx++) {
            int nx = gx + dx, ny = gy + dy;
            if(nx < 0 || nx >= HEATMAP_GRID || ny < 0 || ny >= HEATMAP_GRID) continue;
            int add = (dx == 0 && dy == 0) ? 60 : 15;
            int v = app->heatmap[ny][nx] + add;
            app->heatmap[ny][nx] = (v > 255) ? 255 : (uint8_t)v;
        }
    }
}

void csight_tick(CSIghtApp* app) {
    app->sweep_angle = (app->sweep_angle + 1) & 63;

    for(int i = 0; i < MAX_BLIPS; i++) {
        if(app->blips[i].age > 0) app->blips[i].age -= 2;
    }

    uint32_t now = furi_get_tick();
    if(now - app->heatmap_last_decay_tick > 2 * furi_kernel_get_tick_frequency()) {
        app->heatmap_last_decay_tick = now;
        for(int y = 0; y < HEATMAP_GRID; y++) {
            for(int x = 0; x < HEATMAP_GRID; x++) {
                if(app->heatmap[y][x] > 0) {
                    app->heatmap[y][x] = (app->heatmap[y][x] > 10) ? app->heatmap[y][x] - 10 : 0;
                }
            }
        }
    }

    if(app->target_acquired) {
        uint32_t elapsed = furi_get_tick() - app->target_ts;
        uint32_t flash_ticks = TARGET_FLASH_MS * furi_kernel_get_tick_frequency() / 1000;
        if(elapsed >= flash_ticks) app->target_acquired = false;
    }

    if(app->state == AppStateBooting) {
        app->boot_frame++;
        if(app->boot_frame > 40) {

            csight_uart_init(app);
            csight_send_probe(app);
            app->esp32_probe_ok         = false;
            app->esp32_probe_tried_alt  = false;
            app->esp32_check_start_tick = furi_get_tick();
            app->state                  = AppStateEsp32Check;
            app->boot_frame             = 0;
        }
    }

    if(app->state == AppStateEsp32Check) {
        if(app->esp32_probe_ok) {
            csight_send_handshake(app);
            app->state = AppStateConnecting;
        } else if(furi_get_tick() - app->esp32_check_start_tick > furi_ms_to_ticks(1500)) {
            if(!app->esp32_probe_tried_alt) {

                app->esp32_probe_tried_alt = true;
                csight_uart_deinit(app);
                GpioRemapSettings gpio_remap;
                gpio_remap_settings_load(&gpio_remap);
                gpio_remap.esp32_uart_channel =
                    (gpio_remap.esp32_uart_channel == GpioRemapEsp32UartLpuart)
                        ? GpioRemapEsp32UartUsart
                        : GpioRemapEsp32UartLpuart;
                gpio_remap_settings_save(&gpio_remap);
                csight_uart_init(app);
                csight_send_probe(app);
                app->esp32_check_start_tick = furi_get_tick();
            } else {
                app->esp32_check_focus_settings = false;
                app->state                      = AppStateEsp32NotFound;
            }
        }
    }

    if(app->state == AppStateConnecting) {
        app->boot_frame++;
        if(app->boot_frame > 90) {
            app->state      = AppStateMainMenu;
            app->boot_frame = 0;
        }
    }

    if(app->state == AppStateWebUI) {
        app->boot_frame++;
    }

    if(app->state == AppStateScanning && app->display_mode == DisplayModeVitals) {
        app->boot_frame++;
    }

    if(app->alert_triggered) {
        uint32_t alert_age = furi_get_tick() - app->alert_ts;
        if(alert_age > 5 * furi_kernel_get_tick_frequency()) {
            app->alert_triggered = false;
        }
    }

    if(app->node_found_pending) {
        uint32_t banner_age = furi_get_tick() - app->node_found_ts;
        if(banner_age > 3 * furi_kernel_get_tick_frequency()) {
            app->node_found_pending = false;
        }
    }

    if(app->state == AppStateScanning && app->schedule_start_hour != app->schedule_end_hour) {
        DateTime dt;
        furi_hal_rtc_get_datetime(&dt);
        uint8_t hour = dt.hour;

        bool in_window;
        if(app->schedule_start_hour < app->schedule_end_hour) {

            in_window = (hour >= app->schedule_start_hour && hour < app->schedule_end_hour);
        } else {

            in_window = (hour >= app->schedule_start_hour || hour < app->schedule_end_hour);
        }

        if(in_window != app->alert_armed) {
            app->alert_armed     = in_window;
            app->alert_triggered = false;
        }
    }
}

static void settings_committed(CSIghtApp* app) {
    if(app->esp32_probe_ok) {
        app->state = AppStateMainMenu;
    } else {

        csight_uart_deinit(app);
        csight_uart_init(app);
        csight_send_probe(app);
        app->esp32_probe_ok         = false;
        app->esp32_probe_tried_alt  = false;
        app->esp32_check_start_tick = furi_get_tick();
        app->state                  = AppStateEsp32Check;
    }
}

static void handle_input(CSIghtApp* app, InputKey key, InputType type) {
    if(type != InputTypeShort && type != InputTypeLong && type != InputTypeRepeat) return;

    switch(app->state) {

        case AppStateEsp32NotFound:
            if(key == InputKeyLeft || key == InputKeyRight) {
                app->esp32_check_focus_settings = !app->esp32_check_focus_settings;
            } else if(key == InputKeyOk) {
                if(app->esp32_check_focus_settings) {
                    GpioRemapSettings gpio_remap;
                    gpio_remap_settings_load(&gpio_remap);
                    app->esp32_uart_channel = gpio_remap.esp32_uart_channel;
                    app->state = AppStateConnectSettings;
                } else {
                    csight_send_probe(app);
                    app->esp32_probe_ok         = false;
                    app->esp32_probe_tried_alt  = false;
                    app->esp32_check_start_tick = furi_get_tick();
                    app->state                  = AppStateEsp32Check;
                }
            }
            break;

        case AppStateMainMenu:
            if(key == InputKeyUp && app->menu_idx > 0) {
                app->menu_idx--;
            } else if(key == InputKeyDown && app->menu_idx < MAIN_MENU_COUNT - 1) {
                app->menu_idx++;
            } else if(key == InputKeyOk) {
                switch(app->menu_idx) {
                    case MenuItemScan:
                        app->state              = AppStateScanning;
                        app->session_start_tick = furi_get_tick();
                        app->motion_count       = 0;
                        app->alert_armed        = false;
                        app->alert_triggered    = false;
                        csight_send_channel(app);
                        csight_send_node_positions(app);
                        csight_send_pathloss_gamma(app);
                        csight_log_event(app, "SESSION_START", "");
                        break;
                    case MenuItemWebUI:
                        csight_send_webui_toggle(app);
                        if(app->web_ui_active) {
                            app->state = AppStateWebUI;
                        }
                        break;
                    case MenuItemSettings:
                        app->settings_idx = 0;
                        app->state = AppStateSettings;
                        break;
                    case MenuItemAbout:
                        app->state = AppStateAbout;
                        break;
                    default:
                        break;
                }
            }
            break;

        case AppStateConnectSettings:
            if(key == InputKeyLeft || key == InputKeyRight) {
                app->esp32_uart_channel = (app->esp32_uart_channel == GpioRemapEsp32UartLpuart)
                                               ? GpioRemapEsp32UartUsart
                                               : GpioRemapEsp32UartLpuart;
                GpioRemapSettings gpio_remap = {.esp32_uart_channel = app->esp32_uart_channel};
                gpio_remap_settings_save(&gpio_remap);
            } else if(key == InputKeyOk) {
                app->config_exists = true;
                csight_config_save(app);
                settings_committed(app);
            } else if(key == InputKeyBack) {
                app->state = app->esp32_probe_ok ? AppStateSettings : AppStateEsp32NotFound;
            }
            break;

        case AppStateScanning:
            if(key == InputKeyLeft) {
                app->display_mode = (DisplayMode)((app->display_mode + DISPLAY_MODE_COUNT - 1) % DISPLAY_MODE_COUNT);
                csight_send_mode(app);
            } else if(key == InputKeyRight) {
                app->display_mode = (DisplayMode)((app->display_mode + 1) % DISPLAY_MODE_COUNT);
                csight_send_mode(app);
            }
            if(key == InputKeyUp && app->sensitivity < 10) {
                app->sensitivity++;
                csight_send_sensitivity(app);
            }
            if(key == InputKeyDown && app->sensitivity > 0) {
                app->sensitivity--;
                csight_send_sensitivity(app);
            }
            if(key == InputKeyOk && type == InputTypeShort) {

                csight_send_calibrate(app);
                notification_message(app->notifications, &sequence_blink_cyan_10);
            }
            if(key == InputKeyOk && type == InputTypeLong) {
                if(app->schedule_start_hour != app->schedule_end_hour) {

                    notification_message(app->notifications, &sequence_blink_cyan_10);
                } else {
                    app->alert_armed     = !app->alert_armed;
                    app->alert_triggered = false;
                    notification_message(app->notifications,
                        app->alert_armed ? &sequence_blink_red_10
                                         : &sequence_blink_green_10);
                }
            }
            if(key == InputKeyBack) {
                csight_config_save(app);
                uint32_t elapsed_s = (furi_get_tick() - app->session_start_tick) /
                                      furi_kernel_get_tick_frequency();
                char detail[48];
                snprintf(detail, sizeof(detail), "%lus, %lu events",
                         (unsigned long)elapsed_s, (unsigned long)app->motion_count);
                csight_log_event(app, "SESSION_END", detail);
                app->state = AppStateMainMenu;
            }
            break;

        case AppStateSettings:
            if(key == InputKeyUp && app->settings_idx > 0) {
                app->settings_idx--;
            } else if(key == InputKeyDown && app->settings_idx < SETTINGS_COUNT - 1) {
                app->settings_idx++;
            } else if(key == InputKeyOk) {
                if(app->settings_idx == (uint8_t)SettingRescanCh) {
                    csight_send_channel_auto(app);
                } else if(app->settings_idx == (uint8_t)SettingMeshConfig) {
                    app->mesh_config_node_idx = 1;
                    app->mesh_config_edit_y   = false;
                    app->state = AppStateMeshConfig;
                } else if(app->settings_idx == (uint8_t)SettingForgetNodes) {
                    csight_send_forget_nodes(app);
                    notification_message(app->notifications, &sequence_blink_red_10);
                } else if(app->settings_idx == (uint8_t)SettingSdLogging) {
                    app->log_enabled = !app->log_enabled;
                    if(app->log_enabled) csight_log_init(app);
                } else if(app->settings_idx == (uint8_t)SettingTestAlert) {
                    notification_message(app->notifications, &sequence_blink_red_100);
                } else if(app->settings_idx == (uint8_t)SettingConnection) {
                    GpioRemapSettings gpio_remap;
                    gpio_remap_settings_load(&gpio_remap);
                    app->esp32_uart_channel = gpio_remap.esp32_uart_channel;
                    app->state = AppStateConnectSettings;
                }
            }
            if(app->settings_idx == (uint8_t)SettingSensitivity) {
                if(key == InputKeyLeft  && app->sensitivity > 0)  { app->sensitivity--; csight_send_sensitivity(app); }
                if(key == InputKeyRight && app->sensitivity < 10) { app->sensitivity++; csight_send_sensitivity(app); }
            } else if(app->settings_idx == (uint8_t)SettingChannel) {
                if(key == InputKeyLeft  && app->wifi_channel > 1)  { app->wifi_channel--; csight_send_channel(app); }
                if(key == InputKeyRight && app->wifi_channel < 13) { app->wifi_channel++; csight_send_channel(app); }
            } else if(app->settings_idx == (uint8_t)SettingAlertThresh) {
                if(key == InputKeyLeft  && app->alert_threshold > 10)  app->alert_threshold -= 10;
                if(key == InputKeyRight && app->alert_threshold < 250) app->alert_threshold += 10;
            } else if(app->settings_idx == (uint8_t)SettingPathloss) {
                if(key == InputKeyLeft  && app->pathloss_gamma_x10 > 10) {
                    app->pathloss_gamma_x10--;
                    csight_send_pathloss_gamma(app);
                }
                if(key == InputKeyRight && app->pathloss_gamma_x10 < 50) {
                    app->pathloss_gamma_x10++;
                    csight_send_pathloss_gamma(app);
                }
            } else if(app->settings_idx == (uint8_t)SettingPreset) {

                if(key == InputKeyLeft) {
                    app->sensitivity     = 8;
                    app->alert_threshold = 100;
                    csight_send_sensitivity(app);
                } else if(key == InputKeyRight) {
                    app->sensitivity     = 3;
                    app->alert_threshold = 200;
                    csight_send_sensitivity(app);
                }
            } else if(app->settings_idx == (uint8_t)SettingScheduleStart) {
                if(key == InputKeyLeft)  app->schedule_start_hour = (app->schedule_start_hour + 23) % 24;
                if(key == InputKeyRight) app->schedule_start_hour = (app->schedule_start_hour + 1) % 24;
            } else if(app->settings_idx == (uint8_t)SettingScheduleEnd) {
                if(key == InputKeyLeft)  app->schedule_end_hour = (app->schedule_end_hour + 23) % 24;
                if(key == InputKeyRight) app->schedule_end_hour = (app->schedule_end_hour + 1) % 24;
            }
            if(key == InputKeyBack) {
                csight_config_save(app);
                app->state = AppStateMainMenu;
            }
            break;

        case AppStateMeshConfig: {
            int16_t* target = app->mesh_config_edit_y
                ? &app->mesh_node_y_cm[app->mesh_config_node_idx]
                : &app->mesh_node_x_cm[app->mesh_config_node_idx];

            if(key == InputKeyLeft && app->mesh_config_node_idx > 1) {
                app->mesh_config_node_idx--;
            } else if(key == InputKeyRight && app->mesh_config_node_idx < MESH_MAX_NODES - 1) {
                app->mesh_config_node_idx++;
            } else if(key == InputKeyUp) {
                *target += 10;
                if(*target > 2000) *target = 2000;
                csight_send_node_positions(app);
            } else if(key == InputKeyDown) {
                *target -= 10;
                if(*target < -2000) *target = -2000;
                csight_send_node_positions(app);
            } else if(key == InputKeyOk) {
                app->mesh_config_edit_y = !app->mesh_config_edit_y;
            } else if(key == InputKeyBack) {
                csight_config_save(app);
                csight_send_node_positions(app);
                app->state = AppStateSettings;
            }
            break;
        }

        case AppStateWebUI:
            if(key == InputKeyOk || key == InputKeyBack) {
                if(app->web_ui_active) csight_send_webui_toggle(app);
                app->state = AppStateMainMenu;
            }
            break;

        case AppStateAbout:
            if(key == InputKeyBack || key == InputKeyOk) {
                app->state = AppStateMainMenu;
            }
            break;

        default:
            break;
    }
}

static void draw_cb(Canvas* c, void* ctx) {
    CSIghtApp* app = (CSIghtApp*)ctx;

    switch(app->state) {
        case AppStateBooting:
            csight_draw_boot(c, app);
            break;
        case AppStateEsp32Check:
            csight_draw_esp32_check(c, app);
            break;
        case AppStateEsp32NotFound:
            csight_draw_esp32_not_found(c, app);
            break;
        case AppStateConnecting:
            csight_draw_boot(c, app);
            break;
        case AppStateMainMenu:
            csight_draw_main_menu(c, app);
            break;
        case AppStateConnectSettings:
            csight_draw_connect_settings(c, app);
            break;
        case AppStateScanning:
            switch(app->display_mode) {
                case DisplayModeRadar:     csight_draw_radar(c, app);     break;
                case DisplayModeWaterfall: csight_draw_waterfall(c, app); break;
                case DisplayModeProximity: csight_draw_proximity(c, app); break;
                case DisplayModeVitals:    csight_draw_vitals(c, app);    break;
                case DisplayModeMesh:      csight_draw_mesh(c, app);      break;
                case DisplayModeHeatmap:   csight_draw_heatmap(c, app);   break;
                default:                   csight_draw_radar(c, app);     break;
            }
            break;
        case AppStateSettings:
            csight_draw_settings(c, app);
            break;
        case AppStateMeshConfig:
            csight_draw_mesh_config(c, app);
            break;
        case AppStateWebUI:
            csight_draw_webui(c, app);
            break;
        case AppStateAbout:
            csight_draw_about(c, app);
            break;
        default:
            break;
    }

    if(app->node_found_pending) {
        char banner[24];
        snprintf(banner, sizeof(banner), "Node %d discovered!", app->node_found_id);
        int w = canvas_string_width(c, banner);
        int bx = (128 - w) / 2 - 3;
        canvas_draw_box(c, bx, 24, w + 6, 12);
        canvas_set_color(c, ColorWhite);
        canvas_draw_str(c, bx + 3, 33, banner);
        canvas_set_color(c, ColorBlack);
    }
}

static void input_cb(InputEvent* event, void* ctx) {
    CSIghtApp* app = (CSIghtApp*)ctx;
    furi_message_queue_put(app->event_queue, event, 0);
}

static void timer_cb(void* ctx) {
    CSIghtApp* app = (CSIghtApp*)ctx;
    csight_tick(app);
    view_port_update(app->view_port);
}

CSIghtApp* csight_app_alloc(void) {
    CSIghtApp* app = malloc(sizeof(CSIghtApp));
    memset(app, 0, sizeof(CSIghtApp));

    app->state        = AppStateBooting;
    app->sensitivity  = 5;
    app->display_mode = DisplayModeRadar;
    app->event_queue  = furi_message_queue_alloc(8, sizeof(InputEvent));

    app->config_exists = csight_config_load(app);
    csight_log_init(app);

    app->gui       = furi_record_open(RECORD_GUI);
    app->notifications = furi_record_open(RECORD_NOTIFICATION);
    app->view_port = view_port_alloc();
    view_port_draw_callback_set(app->view_port, draw_cb, app);
    view_port_input_callback_set(app->view_port, input_cb, app);
    gui_add_view_port(app->gui, app->view_port, GuiLayerFullscreen);

    furi_hal_power_insomnia_enter();

    return app;
}

void csight_app_free(CSIghtApp* app) {
    furi_hal_power_insomnia_exit();

    if(app->uart_thread != NULL) {
        csight_uart_deinit(app);
    }
    gui_remove_view_port(app->gui, app->view_port);
    view_port_free(app->view_port);
    furi_record_close(RECORD_NOTIFICATION);
    furi_record_close(RECORD_GUI);
    furi_message_queue_free(app->event_queue);
    free(app);
}

int32_t csight_app(void* p) {
    UNUSED(p);
    CSIghtApp* app = csight_app_alloc();

    FuriTimer* timer = furi_timer_alloc(timer_cb, FuriTimerTypePeriodic, app);
    furi_timer_start(timer, furi_kernel_get_tick_frequency() / 30);

    InputEvent event;
    while(1) {
        if(furi_message_queue_get(app->event_queue, &event, 10) == FuriStatusOk) {

            if(event.key == InputKeyBack &&
               event.type == InputTypeLong &&
               app->state == AppStateMainMenu) break;
            handle_input(app, event.key, event.type);
        }
    }

    furi_timer_stop(timer);
    furi_timer_free(timer);
    csight_app_free(app);
    return 0;
}
