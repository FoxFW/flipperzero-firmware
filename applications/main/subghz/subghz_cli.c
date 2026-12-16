#include "subghz_cli.h"

#include <furi.h>
#include <furi_hal.h>

#include <applications/drivers/subghz/cc1101_ext/cc1101_ext_interconnect.h>
#include <cli/cli_main_commands.h>
#include <toolbox/cli/cli_ansi.h>

#include <lib/subghz/subghz_keystore.h>
#include <lib/subghz/receiver.h>
#include <lib/subghz/transmitter.h>
#include <lib/subghz/subghz_file_encoder_worker.h>
#include <lib/subghz/protocols/protocol_items.h>
#include <lib/subghz/devices/cc1101_int/cc1101_int_interconnect.h>
#include <lib/subghz/devices/devices.h>
#include <lib/subghz/subghz_setting.h>
#include <gui/gui.h>
#include <gui/view_port.h>
#include <input/input.h>
#include <lib/subghz/devices/cc1101_configs.h>

#include <lib/toolbox/args.h>
#include <lib/toolbox/strint.h>
#include <toolbox/pipe.h>

#include "helpers/subghz_chat.h"

#include <notification/notification_messages.h>
#include <flipper_format/flipper_format_i.h>

#include <lib/subghz/blocks/custom_btn.h>

#define SUBGHZ_FREQUENCY_RANGE_STR \
    "299999755...348000000 or 386999938...464000000 or 778999847...928000000"

#define TAG "SubGhzCli"

static void subghz_cli_radio_device_power_on(void) {
    uint8_t attempts = 5;
    while(--attempts > 0) {
        if(furi_hal_power_enable_otg()) break;
    }
    if(attempts == 0) {
        if(furi_hal_power_get_usb_voltage() < 4.5f) {
            FURI_LOG_E(
                "TAG",
                "Error power otg enable. BQ2589 check otg fault = %d",
                furi_hal_power_check_otg_fault() ? 1 : 0);
        }
    }
}

static void subghz_cli_radio_device_power_off(void) {
    if(furi_hal_power_is_otg_enabled()) furi_hal_power_disable_otg();
}

static SubGhzEnvironment* subghz_cli_environment_init(void) {
    SubGhzEnvironment* environment = subghz_environment_alloc();
    if(subghz_environment_load_keystore(environment, SUBGHZ_KEYSTORE_DIR_NAME)) {
        printf("Load_keystore keeloq_mfcodes \033[0;32mOK\033[0m\r\n");
    } else {
        printf("Load_keystore keeloq_mfcodes \033[0;31mERROR\033[0m\r\n");
    }
    if(subghz_environment_load_keystore(environment, SUBGHZ_KEYSTORE_DIR_USER_NAME)) {
        printf("Load_keystore keeloq_mfcodes_user \033[0;32mOK\033[0m\r\n");
    } else {
        printf("Load_keystore keeloq_mfcodes_user \033[0;33mAbsent\033[0m\r\n");
    }
    subghz_environment_set_alutech_at_4n_rainbow_table_file_name(
        environment, SUBGHZ_ALUTECH_AT_4N_DIR_NAME);
    subghz_environment_set_nice_flor_s_rainbow_table_file_name(
        environment, SUBGHZ_NICE_FLOR_S_DIR_NAME);
    subghz_environment_set_protocol_registry(environment, (void*)&subghz_protocol_registry);
    return environment;
}

static const SubGhzDevice* subghz_cli_command_get_device(uint32_t* device_ind);

void subghz_cli_command_tx_carrier(PipeSide* pipe, FuriString* args, void* context) {
    UNUSED(context);
    uint32_t frequency = 433920000;
    uint32_t device_ind = 1;

    if(furi_string_size(args)) {
        if(strint_to_uint32(furi_string_get_cstr(args), NULL, &frequency, 10) !=
           StrintParseNoError) {
            cli_print_usage("subghz tx_carrier", "<Frequency: in Hz>", furi_string_get_cstr(args));
            return;
        }
    }

    subghz_devices_init();
    const SubGhzDevice* device = subghz_cli_command_get_device(&device_ind);
    if(!subghz_devices_is_frequency_valid(device, frequency)) {
        printf(
            "Frequency must be in " SUBGHZ_FREQUENCY_RANGE_STR " range, not %lu\r\n", frequency);
        subghz_devices_deinit();
        subghz_cli_radio_device_power_off();
        return;
    }

    subghz_devices_begin(device);
    subghz_devices_reset(device);
    subghz_devices_load_preset(device, FuriHalSubGhzPresetOok650Async, NULL);
    frequency = subghz_devices_set_frequency(device, frequency);

    const GpioPin* data_gpio = subghz_devices_get_data_gpio(device);
    if(data_gpio) {
        furi_hal_gpio_init(data_gpio, GpioModeOutputPushPull, GpioPullNo, GpioSpeedLow);
        furi_hal_gpio_write(data_gpio, true);
    }

    furi_hal_power_suppress_charge_enter();

    if(subghz_devices_set_tx(device)) {
        printf("Transmitting at frequency %lu Hz (device %lu)\r\n", frequency, device_ind);
        printf("Press CTRL+C to stop\r\n");
        while(!cli_is_pipe_broken_or_is_etx_next_char(pipe)) {
            furi_delay_ms(250);
        }
    } else {
        printf("This frequency can only be used for RX in your settings\r\n");
    }

    furi_hal_power_suppress_charge_exit();

    subghz_devices_sleep(device);
    subghz_devices_end(device);
    subghz_devices_deinit();
    subghz_cli_radio_device_power_off();
}

void subghz_cli_command_rx_carrier(PipeSide* pipe, FuriString* args, void* context) {
    UNUSED(context);
    uint32_t frequency = 433920000;
    uint32_t device_ind = 1;

    if(furi_string_size(args)) {
        if(strint_to_uint32(furi_string_get_cstr(args), NULL, &frequency, 10) !=
           StrintParseNoError) {
            cli_print_usage("subghz rx_carrier", "<Frequency: in Hz>", furi_string_get_cstr(args));
            return;
        }
    }

    subghz_devices_init();
    const SubGhzDevice* device = subghz_cli_command_get_device(&device_ind);
    if(!subghz_devices_is_frequency_valid(device, frequency)) {
        printf(
            "Frequency must be in " SUBGHZ_FREQUENCY_RANGE_STR " range, not %lu\r\n", frequency);
        subghz_devices_deinit();
        subghz_cli_radio_device_power_off();
        return;
    }

    subghz_devices_begin(device);
    subghz_devices_reset(device);
    subghz_devices_load_preset(device, FuriHalSubGhzPresetOok650Async, NULL);
    frequency = subghz_devices_set_frequency(device, frequency);
    printf("Receiving at frequency %lu Hz (device %lu)\r\n", frequency, device_ind);
    printf("Press CTRL+C to stop\r\n");

    furi_hal_power_suppress_charge_enter();

    subghz_devices_set_rx(device);

    while(!cli_is_pipe_broken_or_is_etx_next_char(pipe)) {
        furi_delay_ms(250);
        printf("RSSI: %03.1fdbm\r", (double)subghz_devices_get_rssi(device));
        fflush(stdout);
    }

    furi_hal_power_suppress_charge_exit();

    subghz_devices_sleep(device);
    subghz_devices_end(device);
    subghz_devices_deinit();
    subghz_cli_radio_device_power_off();
}

static const SubGhzDevice* subghz_cli_command_get_device(uint32_t* device_ind) {
    const SubGhzDevice* device = NULL;
    switch(*device_ind) {
    case 1:
        subghz_cli_radio_device_power_on();
        device = subghz_devices_get_by_name(SUBGHZ_DEVICE_CC1101_EXT_NAME);
        break;

    default:
        device = subghz_devices_get_by_name(SUBGHZ_DEVICE_CC1101_INT_NAME);
        break;
    }

    if(!subghz_devices_is_connect(device)) {
        subghz_cli_radio_device_power_off();
        device = subghz_devices_get_by_name(SUBGHZ_DEVICE_CC1101_INT_NAME);
        *device_ind = 0;
    }
    return device;
}

void subghz_cli_command_tx(PipeSide* pipe, FuriString* args, void* context) {
    UNUSED(context);
    uint32_t frequency = 433920000;
    uint32_t key = 0x0074BADE;
    uint32_t repeat = 10;
    uint32_t te = 403;
    uint32_t device_ind = 0;

    if(furi_string_size(args)) {
        char* args_cstr = (char*)furi_string_get_cstr(args);
        StrintParseError parse_err = StrintParseNoError;
        parse_err |= strint_to_uint32(args_cstr, &args_cstr, &key, 16);
        parse_err |= strint_to_uint32(args_cstr, &args_cstr, &frequency, 10);
        parse_err |= strint_to_uint32(args_cstr, &args_cstr, &te, 10);
        parse_err |= strint_to_uint32(args_cstr, &args_cstr, &repeat, 10);
        parse_err |= strint_to_uint32(args_cstr, &args_cstr, &device_ind, 10);
        if(parse_err) {
            cli_print_usage(
                "subghz tx",
                "<3 Byte Key: in hex> <Frequency: in Hz> <Te us> <Repeat count> <Device: 0 - CC1101_INT, 1 - CC1101_EXT>",
                furi_string_get_cstr(args));
            return;
        }
    }
    subghz_devices_init();
    const SubGhzDevice* device = subghz_cli_command_get_device(&device_ind);
    if(!subghz_devices_is_frequency_valid(device, frequency)) {
        printf(
            "Frequency must be in " SUBGHZ_FREQUENCY_RANGE_STR " range, not %lu\r\n", frequency);
        subghz_devices_deinit();
        subghz_cli_radio_device_power_off();
        return;
    }
    printf(
        "Transmitting at %lu, key %lx, te %lu, repeat %lu device %lu. Press CTRL+C to stop\r\n",
        frequency,
        key,
        te,
        repeat,
        device_ind);

    FuriString* flipper_format_string = furi_string_alloc_printf(
        "Protocol: Princeton\n"
        "Bit: 24\n"
        "Key: 00 00 00 00 00 %02X %02X %02X\n"
        "TE: %lu\n"
        "Repeat: %lu\n",
        (uint8_t)((key >> 16) & 0xFFU),
        (uint8_t)((key >> 8) & 0xFFU),
        (uint8_t)(key & 0xFFU),
        te,
        repeat);
    FlipperFormat* flipper_format = flipper_format_string_alloc();
    Stream* stream = flipper_format_get_raw_stream(flipper_format);
    stream_clean(stream);
    stream_write_cstring(stream, furi_string_get_cstr(flipper_format_string));
    furi_string_free(flipper_format_string);

    SubGhzEnvironment* environment = subghz_environment_alloc();
    subghz_environment_set_protocol_registry(environment, (void*)&subghz_protocol_registry);

    SubGhzTransmitter* transmitter = subghz_transmitter_alloc_init(environment, "Princeton");
    if(!transmitter) {

        printf("Princeton encoder unavailable (SD card or enc_princeton.fal missing)\r\n");
        flipper_format_free(flipper_format);
        subghz_environment_free(environment);
        subghz_devices_deinit();
        subghz_cli_radio_device_power_off();
        return;
    }
    subghz_transmitter_deserialize(transmitter, flipper_format);

    subghz_devices_begin(device);
    subghz_devices_reset(device);
    subghz_devices_load_preset(device, FuriHalSubGhzPresetOok650Async, NULL);
    frequency = subghz_devices_set_frequency(device, frequency);

    furi_hal_power_suppress_charge_enter();
    if(subghz_devices_start_async_tx(device, subghz_transmitter_yield, transmitter)) {
        while(
            !(subghz_devices_is_async_complete_tx(device) ||
              cli_is_pipe_broken_or_is_etx_next_char(pipe))) {
            printf(".");
            fflush(stdout);
            furi_delay_ms(333);
        }
        subghz_devices_stop_async_tx(device);

    } else {
        printf("Frequency is outside of default range. Check docs.\r\n");
    }

    subghz_devices_sleep(device);
    subghz_devices_end(device);
    subghz_devices_deinit();
    subghz_cli_radio_device_power_off();

    furi_hal_power_suppress_charge_exit();

    flipper_format_free(flipper_format);
    subghz_transmitter_free(transmitter);
    subghz_environment_free(environment);
}

typedef struct {
    volatile bool overrun;
    FuriStreamBuffer* stream;
    size_t packet_count;
    bool foxden;
    uint32_t frequency;
    const char* preset_name;
    const uint8_t* preset_data;
    size_t preset_data_size;
    volatile bool back_pressed;
} SubGhzCliCommandRx;

static void subghz_cli_command_rx_capture_callback(bool level, uint32_t duration, void* context) {
    SubGhzCliCommandRx* instance = context;

    LevelDuration level_duration = level_duration_make(level, duration);
    if(instance->overrun) {
        instance->overrun = false;
        level_duration = level_duration_reset();
    }
    size_t ret =
        furi_stream_buffer_send(instance->stream, &level_duration, sizeof(LevelDuration), 0);
    if(sizeof(LevelDuration) != ret) instance->overrun = true;
}

static void fox_rx_input_callback(InputEvent* event, void* context) {
    SubGhzCliCommandRx* instance = context;
    if(event->key == InputKeyBack && event->type == InputTypeShort) {
        instance->back_pressed = true;
    }
}

static void fox_rx_draw_callback(Canvas* canvas, void* ctx) {
    UNUSED(ctx);
    canvas_clear(canvas);
    canvas_set_font(canvas, FontPrimary);
    canvas_draw_str_aligned(canvas, 64, 18, AlignCenter, AlignCenter, "FoxDen");
    canvas_set_font(canvas, FontSecondary);
    canvas_draw_str_aligned(canvas, 64, 34, AlignCenter, AlignCenter, "Sub-GHz Read");
    canvas_draw_str_aligned(canvas, 64, 50, AlignCenter, AlignCenter, "RX in progress...");
}

static void subghz_cli_command_rx_callback(
    SubGhzReceiver* receiver,
    SubGhzProtocolDecoderBase* decoder_base,
    void* context) {
    SubGhzCliCommandRx* instance = context;
    instance->packet_count++;

    if(instance->foxden) {
        FlipperFormat* fox_ff = flipper_format_string_alloc();
        FuriString* fox_preset_name = furi_string_alloc_printf("%s", instance->preset_name);
        SubGhzRadioPreset fox_preset = {
            .name = fox_preset_name,
            .frequency = instance->frequency,
            .data = (uint8_t*)instance->preset_data,
            .data_size = instance->preset_data_size,
        };
        if(subghz_protocol_decoder_base_serialize(decoder_base, fox_ff, &fox_preset) ==
           SubGhzProtocolStatusOk) {
            Stream* fox_stream = flipper_format_get_raw_stream(fox_ff);
            size_t fox_size = stream_size(fox_stream);
            stream_rewind(fox_stream);
            printf("<FOXRX cnt=%zu>\r\n", instance->packet_count);
            uint8_t fox_buf[64];
            while(fox_size) {
                size_t fox_want = fox_size < sizeof(fox_buf) ? fox_size : sizeof(fox_buf);
                size_t fox_got = stream_read(fox_stream, fox_buf, fox_want);
                if(!fox_got) break;
                printf("%.*s", (int)fox_got, (const char*)fox_buf);
                fox_size -= fox_got;
            }
            printf("</FOXRX>\r\n");
        } else {
            FuriString* fox_text = furi_string_alloc();
            subghz_protocol_decoder_base_get_string(decoder_base, fox_text);
            printf(
                "<FOXRX cnt=%zu nosave=1>\r\n%s</FOXRX>\r\n",
                instance->packet_count,
                furi_string_get_cstr(fox_text));
            furi_string_free(fox_text);
        }
        fflush(stdout);
        furi_string_free(fox_preset_name);
        flipper_format_free(fox_ff);
        subghz_receiver_reset(receiver);
    } else {
        FuriString* text = furi_string_alloc();
        subghz_protocol_decoder_base_get_string(decoder_base, text);
        subghz_receiver_reset(receiver);
        printf("%s", furi_string_get_cstr(text));
        furi_string_free(text);
    }
}

static void subghz_cli_command_rx_impl(
    PipeSide* pipe,
    FuriString* args,
    void* context,
    bool foxden) {
    UNUSED(context);
    uint32_t frequency = 433920000;
    uint32_t device_ind = 0;
    const char* preset_arg = "";

    if(furi_string_size(args)) {
        char* args_cstr = (char*)furi_string_get_cstr(args);
        StrintParseError parse_err = StrintParseNoError;
        parse_err |= strint_to_uint32(args_cstr, &args_cstr, &frequency, 10);
        parse_err |= strint_to_uint32(args_cstr, &args_cstr, &device_ind, 10);
        if(parse_err) {
            cli_print_usage(
                "subghz rx",
                "<Frequency: in Hz> <Device: 0 - CC1101_INT, 1 - CC1101_EXT>",
                furi_string_get_cstr(args));
            return;
        }
        while(*args_cstr == ' ') args_cstr++;
        preset_arg = args_cstr;
    }
    subghz_devices_init();
    const SubGhzDevice* device = subghz_cli_command_get_device(&device_ind);
    if(!subghz_devices_is_frequency_valid(device, frequency)) {
        printf(
            "Frequency must be in " SUBGHZ_FREQUENCY_RANGE_STR " range, not %lu\r\n", frequency);
        subghz_devices_deinit();
        subghz_cli_radio_device_power_off();
        return;
    }

    SubGhzSetting* fox_setting = NULL;
    const uint8_t* fox_preset_data = NULL;
    size_t fox_preset_data_size = 0;
    const char* fox_preset_name = "AM650";
    bool fox_is_builtin = false;
    if(!strcmp(preset_arg, "AM270")) { fox_preset_name = "AM270"; fox_is_builtin = true; }
    else if(!strcmp(preset_arg, "AM650")) { fox_preset_name = "AM650"; fox_is_builtin = true; }
    else if(!strcmp(preset_arg, "FM238")) { fox_preset_name = "FM238"; fox_is_builtin = true; }
    else if(!strcmp(preset_arg, "FM476")) { fox_preset_name = "FM476"; fox_is_builtin = true; }
    else if(!strcmp(preset_arg, "FM12K")) { fox_preset_name = "FM12K"; fox_is_builtin = true; }
    if(!fox_is_builtin && preset_arg[0] != '\0') {
        fox_setting = subghz_setting_alloc();
        subghz_setting_load(fox_setting, EXT_PATH("subghz/assets/setting_user"));
        int fox_idx = subghz_setting_get_inx_preset_by_name(fox_setting, preset_arg);
        if(fox_idx >= 0) {
            fox_preset_name = subghz_setting_get_preset_name(fox_setting, fox_idx);
            fox_preset_data = subghz_setting_get_preset_data(fox_setting, fox_idx);
            fox_preset_data_size = subghz_setting_get_preset_data_size(fox_setting, fox_idx);
        }
    }

    SubGhzCliCommandRx* instance = malloc(sizeof(SubGhzCliCommandRx));
    instance->stream =
        furi_stream_buffer_alloc(sizeof(LevelDuration) * 1024, sizeof(LevelDuration));

    SubGhzEnvironment* environment = subghz_cli_environment_init();

    SubGhzReceiver* receiver = subghz_receiver_alloc_init(environment);
    subghz_receiver_set_filter(receiver, SubGhzProtocolFlag_Decodable);
    subghz_receiver_set_rx_callback(receiver, subghz_cli_command_rx_callback, instance);

    subghz_devices_begin(device);
    subghz_devices_reset(device);
    FuriHalSubGhzPreset fox_enum = FuriHalSubGhzPresetCustom;
    if(!strcmp(fox_preset_name, "AM270")) fox_enum = FuriHalSubGhzPresetOok270Async;
    else if(!strcmp(fox_preset_name, "AM650")) fox_enum = FuriHalSubGhzPresetOok650Async;
    else if(!strcmp(fox_preset_name, "FM238")) fox_enum = FuriHalSubGhzPreset2FSKDev238Async;
    else if(!strcmp(fox_preset_name, "FM476")) fox_enum = FuriHalSubGhzPreset2FSKDev476Async;
    else if(!strcmp(fox_preset_name, "FM12K")) fox_enum = FuriHalSubGhzPreset2FSKDev12KAsync;
    if(fox_enum != FuriHalSubGhzPresetCustom) {
        subghz_devices_load_preset(device, fox_enum, NULL);
    } else if(fox_preset_data) {
        subghz_devices_load_preset(device, FuriHalSubGhzPresetCustom, (uint8_t*)fox_preset_data);
    } else {
        subghz_devices_load_preset(device, FuriHalSubGhzPresetOok650Async, NULL);
    }
    frequency = subghz_devices_set_frequency(device, frequency);

    furi_hal_power_suppress_charge_enter();

    instance->overrun = false;
    instance->packet_count = 0;
    instance->foxden = foxden;
    instance->frequency = frequency;
    instance->preset_name = fox_preset_name;
    instance->preset_data = fox_preset_data;
    instance->preset_data_size = fox_preset_data_size;
    instance->back_pressed = false;

    NotificationApp* fox_notif = NULL;
    Gui* fox_gui = NULL;
    ViewPort* fox_vp = NULL;
    if(foxden) {
        fox_notif = furi_record_open(RECORD_NOTIFICATION);
        notification_message(fox_notif, &sequence_blink_stop);
        notification_message(fox_notif, &sequence_blink_start_cyan);
        fox_gui = furi_record_open(RECORD_GUI);
        fox_vp = view_port_alloc();
        view_port_draw_callback_set(fox_vp, fox_rx_draw_callback, NULL);
        view_port_input_callback_set(fox_vp, fox_rx_input_callback, instance);
        gui_add_view_port(fox_gui, fox_vp, GuiLayerFullscreen);
    }

    subghz_devices_start_async_rx(device, subghz_cli_command_rx_capture_callback, instance);

    printf(
        "Listening at frequency: %lu device: %lu. Press CTRL+C to stop\r\n",
        frequency,
        device_ind);
    LevelDuration level_duration;
    while(!cli_is_pipe_broken_or_is_etx_next_char(pipe) && !instance->back_pressed) {
        int ret = furi_stream_buffer_receive(
            instance->stream, &level_duration, sizeof(LevelDuration), 10);
        if(ret == sizeof(LevelDuration)) {
            if(level_duration_is_reset(level_duration)) {
                printf(".");
                subghz_receiver_reset(receiver);
            } else {
                bool level = level_duration_get_level(level_duration);
                uint32_t duration = level_duration_get_duration(level_duration);
                subghz_receiver_decode(receiver, level, duration);
            }
        }
    }

    subghz_devices_stop_async_rx(device);

    if(foxden) {
        gui_remove_view_port(fox_gui, fox_vp);
        view_port_free(fox_vp);
        furi_record_close(RECORD_GUI);
        notification_message(fox_notif, &sequence_blink_stop);
        furi_record_close(RECORD_NOTIFICATION);
        printf("<FOXEND>\r\n");
    }

    subghz_devices_sleep(device);
    subghz_devices_end(device);
    subghz_devices_deinit();
    subghz_cli_radio_device_power_off();

    furi_hal_power_suppress_charge_exit();

    printf("\r\nPackets received %zu\r\n", instance->packet_count);

    subghz_receiver_free(receiver);
    subghz_environment_free(environment);
    furi_stream_buffer_free(instance->stream);
    free(instance);

    if(fox_setting) subghz_setting_free(fox_setting);
}

void subghz_cli_command_rx(PipeSide* pipe, FuriString* args, void* context) {
    subghz_cli_command_rx_impl(pipe, args, context, false);
}

void subghz_cli_command_rx_foxden(PipeSide* pipe, FuriString* args, void* context) {
    subghz_cli_command_rx_impl(pipe, args, context, true);
}

void subghz_cli_command_presets(PipeSide* pipe, FuriString* args, void* context) {
    UNUSED(pipe);
    UNUSED(args);
    UNUSED(context);
    SubGhzSetting* setting = subghz_setting_alloc();
    subghz_setting_load(setting, EXT_PATH("subghz/assets/setting_user"));
    size_t count = subghz_setting_get_preset_count(setting);
    for(size_t i = 0; i < count; i++) {
        printf("<FOXPRESET %s>\r\n", subghz_setting_get_preset_name(setting, i));
    }
    subghz_setting_free(setting);
}

static void subghz_cli_command_rx_raw_impl(
    PipeSide* pipe,
    FuriString* args,
    void* context,
    bool foxden) {
    UNUSED(context);
    uint32_t frequency = 433920000;
    uint32_t device_ind = 1;
    const char* fox_preset_arg = "";

    if(furi_string_size(args)) {
        char* fox_args = (char*)furi_string_get_cstr(args);
        if(strint_to_uint32(fox_args, &fox_args, &frequency, 10) != StrintParseNoError) {
            cli_print_usage(
                "subghz rx",
                "<Frequency: in Hz> [AM650|AM270|FM238|FM476|FM12K]",
                furi_string_get_cstr(args));
            return;
        }
        while(*fox_args == ' ') fox_args++;
        fox_preset_arg = fox_args;
    }

    subghz_devices_init();
    const SubGhzDevice* device = subghz_cli_command_get_device(&device_ind);
    if(!subghz_devices_is_frequency_valid(device, frequency)) {
        printf(
            "Frequency must be in " SUBGHZ_FREQUENCY_RANGE_STR " range, not %lu\r\n", frequency);
        subghz_devices_deinit();
        subghz_cli_radio_device_power_off();
        return;
    }

    const uint8_t* fox_preset_regs = subghz_device_cc1101_preset_ook_650khz_async_regs;
    const char* fox_preset_name = "AM650";
    SubGhzSetting* fox_setting = NULL;
    if(foxden && fox_preset_arg[0] != '\0') {
        bool fox_is_builtin = true;
        if(!strcmp(fox_preset_arg, "AM650")) {
            fox_preset_regs = subghz_device_cc1101_preset_ook_650khz_async_regs;
            fox_preset_name = "AM650";
        } else if(!strcmp(fox_preset_arg, "AM270")) {
            fox_preset_regs = subghz_device_cc1101_preset_ook_270khz_async_regs;
            fox_preset_name = "AM270";
        } else if(!strcmp(fox_preset_arg, "FM238")) {
            fox_preset_regs = subghz_device_cc1101_preset_2fsk_dev2_38khz_async_regs;
            fox_preset_name = "FM238";
        } else if(!strcmp(fox_preset_arg, "FM476")) {
            fox_preset_regs = subghz_device_cc1101_preset_2fsk_dev47_6khz_async_regs;
            fox_preset_name = "FM476";
        } else if(!strcmp(fox_preset_arg, "FM12K")) {
            fox_preset_regs = subghz_device_cc1101_preset_2fsk_dev12khz_async_regs;
            fox_preset_name = "FM12K";
        } else {
            fox_is_builtin = false;
        }
        if(!fox_is_builtin) {
            fox_setting = subghz_setting_alloc();
            subghz_setting_load(fox_setting, EXT_PATH("subghz/assets/setting_user"));
            int fox_idx = subghz_setting_get_inx_preset_by_name(fox_setting, fox_preset_arg);
            if(fox_idx >= 0) {
                fox_preset_name = subghz_setting_get_preset_name(fox_setting, fox_idx);
                fox_preset_regs = subghz_setting_get_preset_data(fox_setting, fox_idx);
            }
        }
    }

    SubGhzCliCommandRx* instance = malloc(sizeof(SubGhzCliCommandRx));
    instance->stream =
        furi_stream_buffer_alloc(sizeof(LevelDuration) * 1024, sizeof(LevelDuration));
    instance->overrun = false;
    instance->packet_count = 0;
    instance->foxden = foxden;
    instance->frequency = frequency;
    instance->preset_name = fox_preset_name;
    instance->preset_data = NULL;
    instance->preset_data_size = 0;
    instance->back_pressed = false;

    subghz_devices_begin(device);
    subghz_devices_reset(device);
    subghz_devices_load_preset(device, FuriHalSubGhzPresetCustom, (uint8_t*)fox_preset_regs);
    frequency = subghz_devices_set_frequency(device, frequency);

    furi_hal_power_suppress_charge_enter();

    NotificationApp* fox_notif = NULL;
    Gui* fox_gui = NULL;
    ViewPort* fox_vp = NULL;
    if(foxden) {
        fox_notif = furi_record_open(RECORD_NOTIFICATION);
        notification_message(fox_notif, &sequence_blink_stop);
        notification_message(fox_notif, &sequence_blink_start_cyan);
        fox_gui = furi_record_open(RECORD_GUI);
        fox_vp = view_port_alloc();
        view_port_draw_callback_set(fox_vp, fox_rx_draw_callback, NULL);
        view_port_input_callback_set(fox_vp, fox_rx_input_callback, instance);
        gui_add_view_port(fox_gui, fox_vp, GuiLayerFullscreen);
    }

    subghz_devices_start_async_rx(device, subghz_cli_command_rx_capture_callback, instance);

    printf("Listening at %lu. Press CTRL+C to stop\r\n", frequency);
    LevelDuration level_duration;
    size_t counter = 0;
    while(!cli_is_pipe_broken_or_is_etx_next_char(pipe) && !instance->back_pressed) {
        int ret = furi_stream_buffer_receive(
            instance->stream, &level_duration, sizeof(LevelDuration), 10);
        if(ret == 0) {
            continue;
        }
        if(ret != sizeof(LevelDuration)) {
            puts("stream corrupt");
            break;
        }
        if(level_duration_is_reset(level_duration)) {
            puts(". ");
        } else {
            bool level = level_duration_get_level(level_duration);
            uint32_t duration = level_duration_get_duration(level_duration);
            printf("%c%lu ", level ? '+' : '-', duration);
        }
        furi_thread_stdout_flush();
        counter++;
        if(counter > 255) {
            puts("\r\n");
            counter = 0;
        }
    }

    subghz_devices_stop_async_rx(device);
    subghz_devices_sleep(device);
    subghz_devices_end(device);
    subghz_devices_deinit();
    subghz_cli_radio_device_power_off();

    furi_hal_power_suppress_charge_exit();

    if(foxden) {
        gui_remove_view_port(fox_gui, fox_vp);
        view_port_free(fox_vp);
        furi_record_close(RECORD_GUI);
        notification_message(fox_notif, &sequence_blink_stop);
        furi_record_close(RECORD_NOTIFICATION);
        printf("<FOXEND>\r\n");
    }

    furi_stream_buffer_free(instance->stream);
    free(instance);
    if(fox_setting) subghz_setting_free(fox_setting);
}

void subghz_cli_command_rx_raw(PipeSide* pipe, FuriString* args, void* context) {
    subghz_cli_command_rx_raw_impl(pipe, args, context, false);
}

void subghz_cli_command_rx_raw_foxden(PipeSide* pipe, FuriString* args, void* context) {
    subghz_cli_command_rx_raw_impl(pipe, args, context, true);
}

void subghz_cli_command_decode_raw(PipeSide* pipe, FuriString* args, void* context) {
    UNUSED(context);
    FuriString* file_name = furi_string_alloc();
    furi_string_set(file_name, EXT_PATH("subghz/test.sub"));

    Storage* storage = furi_record_open(RECORD_STORAGE);
    FlipperFormat* fff_data_file = flipper_format_file_alloc(storage);
    FuriString* temp_str = furi_string_alloc();
    uint32_t temp_data32;
    bool check_file = false;

    do {
        if(furi_string_size(args)) {
            if(!args_read_string_and_trim(args, file_name)) {
                cli_print_usage(
                    "subghz decode_raw", "<file_name: path_RAW_file>", furi_string_get_cstr(args));
                break;
            }
        }

        if(!flipper_format_file_open_existing(fff_data_file, furi_string_get_cstr(file_name))) {
            printf(
                "subghz decode_raw \033[0;31mError open file\033[0m %s\r\n",
                furi_string_get_cstr(file_name));
            break;
        }

        if(!flipper_format_read_header(fff_data_file, temp_str, &temp_data32)) {
            printf("subghz decode_raw \033[0;31mMissing or incorrect header\033[0m\r\n");
            break;
        }

        if(!strcmp(furi_string_get_cstr(temp_str), SUBGHZ_RAW_FILE_TYPE) &&
           temp_data32 == SUBGHZ_KEY_FILE_VERSION) {
        } else {
            printf("subghz decode_raw \033[0;31mType or version mismatch\033[0m\r\n");
            break;
        }

        check_file = true;
    } while(false);

    furi_string_free(temp_str);
    flipper_format_free(fff_data_file);
    furi_record_close(RECORD_STORAGE);

    if(check_file) {

        SubGhzCliCommandRx* instance = malloc(sizeof(SubGhzCliCommandRx));
        instance->stream = NULL;
        instance->overrun = false;
        instance->packet_count = 0;
        instance->foxden = false;
        instance->frequency = 0;
        instance->preset_name = "AM650";
        instance->preset_data = NULL;
        instance->preset_data_size = 0;
        instance->back_pressed = false;

        SubGhzEnvironment* environment = subghz_cli_environment_init();

        SubGhzReceiver* receiver = subghz_receiver_alloc_init(environment);
        subghz_receiver_set_filter(receiver, SubGhzProtocolFlag_Decodable);
        subghz_receiver_set_rx_callback(receiver, subghz_cli_command_rx_callback, instance);

        SubGhzFileEncoderWorker* file_worker_encoder = subghz_file_encoder_worker_alloc();
        if(subghz_file_encoder_worker_start(
               file_worker_encoder, furi_string_get_cstr(file_name), NULL)) {

            furi_delay_ms(100);
        }

        printf(
            "Listening at \033[0;33m%s\033[0m.\r\n\r\nPress CTRL+C to stop\r\n\r\n",
            furi_string_get_cstr(file_name));

        LevelDuration level_duration;
        while(!cli_is_pipe_broken_or_is_etx_next_char(pipe)) {
            furi_delay_us(500);
            level_duration = subghz_file_encoder_worker_get_level_duration(file_worker_encoder);
            if(!level_duration_is_reset(level_duration)) {
                bool level = level_duration_get_level(level_duration);
                uint32_t duration = level_duration_get_duration(level_duration);
                subghz_receiver_decode(receiver, level, duration);
            } else {
                break;
            }
        }

        printf("\r\nPackets received \033[0;32m%zu\033[0m\r\n", instance->packet_count);

        subghz_receiver_free(receiver);
        subghz_environment_free(environment);

        if(subghz_file_encoder_worker_is_running(file_worker_encoder)) {
            subghz_file_encoder_worker_stop(file_worker_encoder);
        }
        subghz_file_encoder_worker_free(file_worker_encoder);
        free(instance);
    }
    furi_string_free(file_name);
}

static FuriHalSubGhzPreset subghz_cli_get_preset_name(const char* preset_name) {
    FuriHalSubGhzPreset preset = FuriHalSubGhzPresetIDLE;
    if(!strcmp(preset_name, "FuriHalSubGhzPresetOok270Async")) {
        preset = FuriHalSubGhzPresetOok270Async;
    } else if(!strcmp(preset_name, "FuriHalSubGhzPresetOok650Async")) {
        preset = FuriHalSubGhzPresetOok650Async;
    } else if(!strcmp(preset_name, "FuriHalSubGhzPreset2FSKDev238Async")) {
        preset = FuriHalSubGhzPreset2FSKDev238Async;
    } else if(!strcmp(preset_name, "FuriHalSubGhzPreset2FSKDev12KAsync")) {
        preset = FuriHalSubGhzPreset2FSKDev12KAsync;
    } else if(!strcmp(preset_name, "FuriHalSubGhzPreset2FSKDev476Async")) {
        preset = FuriHalSubGhzPreset2FSKDev476Async;
    } else if(!strcmp(preset_name, "FuriHalSubGhzPresetCustom")) {
        preset = FuriHalSubGhzPresetCustom;
    } else {
        printf("subghz tx_from_file: unknown preset");
    }
    return preset;
}

void subghz_cli_command_tx_from_file(PipeSide* pipe, FuriString* args, void* context) {
    UNUSED(context);
    FuriString* file_name;
    file_name = furi_string_alloc();
    furi_string_set(file_name, EXT_PATH("subghz/test.sub"));
    uint32_t repeat = 10;
    uint32_t device_ind = 0;

    Storage* storage = furi_record_open(RECORD_STORAGE);
    FlipperFormat* fff_data_file = flipper_format_file_alloc(storage);
    FlipperFormat* fff_data_raw = flipper_format_string_alloc();
    FuriString* temp_str;
    temp_str = furi_string_alloc();
    uint32_t temp_data32;
    bool check_file = false;
    const SubGhzDevice* device = NULL;

    uint32_t frequency = 0;
    SubGhzTransmitter* transmitter = NULL;

    subghz_devices_init();

    SubGhzEnvironment* environment = subghz_cli_environment_init();

    do {
        if(furi_string_size(args)) {
            if(!args_read_string_and_trim(args, file_name)) {
                cli_print_usage(
                    "subghz tx_from_file: ",
                    "<file_name: path_file> <Repeat count> <Device: 0 - CC1101_INT, 1 - CC1101_EXT>",
                    furi_string_get_cstr(args));
                break;
            }
        }

        if(furi_string_size(args)) {
            char* args_cstr = (char*)furi_string_get_cstr(args);
            StrintParseError parse_err = StrintParseNoError;
            parse_err |= strint_to_uint32(args_cstr, &args_cstr, &repeat, 10);
            parse_err |= strint_to_uint32(args_cstr, &args_cstr, &device_ind, 10);
            if(parse_err) {
                cli_print_usage(
                    "subghz tx_from_file:",
                    "<file_name: path_file> <Repeat count> <Device: 0 - CC1101_INT, 1 - CC1101_EXT>",
                    furi_string_get_cstr(args));
                break;
            }
        }

        device = subghz_cli_command_get_device(&device_ind);
        if(device == NULL) {
            printf("subghz tx_from_file: \033[0;31mError device not found\033[0m\r\n");
            break;
        }

        if(!flipper_format_file_open_existing(fff_data_file, furi_string_get_cstr(file_name))) {
            printf(
                "subghz tx_from_file: \033[0;31mError open file\033[0m %s\r\n",
                furi_string_get_cstr(file_name));
            break;
        }

        if(!flipper_format_read_header(fff_data_file, temp_str, &temp_data32)) {
            printf("subghz tx_from_file: \033[0;31mMissing or incorrect header\033[0m\r\n");
            break;
        }

        if(((!strcmp(furi_string_get_cstr(temp_str), SUBGHZ_KEY_FILE_TYPE)) ||
            (!strcmp(furi_string_get_cstr(temp_str), SUBGHZ_RAW_FILE_TYPE))) &&
           temp_data32 == SUBGHZ_KEY_FILE_VERSION) {
        } else {
            printf("subghz tx_from_file: \033[0;31mType or version mismatch\033[0m\r\n");
            break;
        }

        if(!flipper_format_read_uint32(fff_data_file, "Frequency", &frequency, 1)) {
            printf("subghz tx_from_file: \033[0;31mMissing Frequency\033[0m\r\n");
            break;
        }

        if(!subghz_devices_is_frequency_valid(device, frequency)) {
            printf("subghz tx_from_file: \033[0;31mFrequency not supported\033[0m\r\n");
            break;
        }

        if(!flipper_format_read_string(fff_data_file, "Preset", temp_str)) {
            printf("subghz tx_from_file: \033[0;31mMissing Preset\033[0m\r\n");
            break;
        }

        subghz_devices_begin(device);
        subghz_devices_reset(device);

        if(!strcmp(furi_string_get_cstr(temp_str), "FuriHalSubGhzPresetCustom")) {
            uint8_t* custom_preset_data;
            uint32_t custom_preset_data_size;
            if(!flipper_format_get_value_count(fff_data_file, "Custom_preset_data", &temp_data32))
                break;
            if(!temp_data32 || (temp_data32 % 2)) {
                printf("subghz tx_from_file: \033[0;31mCustom_preset_data size error\033[0m\r\n");
                break;
            }
            custom_preset_data_size = sizeof(uint8_t) * temp_data32;
            custom_preset_data = malloc(custom_preset_data_size);
            if(!flipper_format_read_hex(
                   fff_data_file,
                   "Custom_preset_data",
                   custom_preset_data,
                   custom_preset_data_size)) {
                printf("subghz tx_from_file: \033[0;31mCustom_preset_data read error\033[0m\r\n");
                break;
            }
            subghz_devices_load_preset(
                device,
                subghz_cli_get_preset_name(furi_string_get_cstr(temp_str)),
                custom_preset_data);
            free(custom_preset_data);
        } else {
            subghz_devices_load_preset(
                device, subghz_cli_get_preset_name(furi_string_get_cstr(temp_str)), NULL);
        }

        subghz_devices_set_frequency(device, frequency);

        if(!flipper_format_read_string(fff_data_file, "Protocol", temp_str)) {
            printf("subghz tx_from_file: \033[0;31mMissing protocol\033[0m\r\n");
            break;
        }

        SubGhzProtocolStatus status;
        bool is_init_protocol = true;
        if(!strcmp(furi_string_get_cstr(temp_str), "RAW")) {
            subghz_protocol_raw_gen_fff_data(
                fff_data_raw, furi_string_get_cstr(file_name), subghz_devices_get_name(device));

            transmitter =
                subghz_transmitter_alloc_init(environment, furi_string_get_cstr(temp_str));
            if(transmitter == NULL) {
                printf("subghz tx_from_file: \033[0;31mError transmitter\033[0m\r\n");
                is_init_protocol = false;
            }

            if(is_init_protocol) {
                status = subghz_transmitter_deserialize(transmitter, fff_data_raw);
                if(status != SubGhzProtocolStatusOk) {
                    printf(
                        "subghz tx_from_file: \033[0;31mError deserialize protocol\033[0m %d\r\n",
                        status);
                    is_init_protocol = false;
                }
            }

        } else {
            flipper_format_insert_or_update_uint32(fff_data_file, "Repeat", &repeat, 1);

            transmitter =
                subghz_transmitter_alloc_init(environment, furi_string_get_cstr(temp_str));
            if(transmitter == NULL) {
                printf("subghz tx_from_file: \033[0;31mError transmitter\033[0m\r\n");
                is_init_protocol = false;
            }
            if(is_init_protocol) {
                status = subghz_transmitter_deserialize(transmitter, fff_data_file);
                if(status != SubGhzProtocolStatusOk) {
                    printf(
                        "subghz tx_from_file: \033[0;31mError deserialize protocol\033[0m %d\r\n",
                        status);
                    is_init_protocol = false;
                }
            }

            flipper_format_delete_key(fff_data_file, "Repeat");
        }

        if(is_init_protocol) {
            check_file = true;
        } else {
            subghz_devices_sleep(device);
            subghz_devices_end(device);
            subghz_transmitter_free(transmitter);
        }

    } while(false);

    flipper_format_free(fff_data_file);
    furi_record_close(RECORD_STORAGE);

    if(check_file) {
        furi_hal_power_suppress_charge_enter();

        NotificationApp* notification = furi_record_open(RECORD_NOTIFICATION);
        notification_message(notification, &sequence_blink_stop);
        notification_message(notification, &sequence_blink_start_magenta);

        printf(
            "Listening at \033[0;33m%s\033[0m. Frequency=%lu, Protocol=%s\r\n\r\nPress CTRL+C to stop\r\n\r\n",
            furi_string_get_cstr(file_name),
            frequency,
            furi_string_get_cstr(temp_str));
        do {

            furi_delay_ms(200);
            if(subghz_devices_start_async_tx(device, subghz_transmitter_yield, transmitter)) {
                while(
                    !(subghz_devices_is_async_complete_tx(device) ||
                      cli_is_pipe_broken_or_is_etx_next_char(pipe))) {
                    printf(".");
                    fflush(stdout);
                    furi_delay_ms(333);
                }
                subghz_devices_stop_async_tx(device);

            } else {
                printf("Transmission on this frequency is restricted in your settings\r\n");
            }

            if(!strcmp(furi_string_get_cstr(temp_str), "RAW")) {
                subghz_transmitter_stop(transmitter);
                repeat--;
                if(!cli_is_pipe_broken_or_is_etx_next_char(pipe) && repeat)
                    subghz_transmitter_deserialize(transmitter, fff_data_raw);
            }

        } while(!cli_is_pipe_broken_or_is_etx_next_char(pipe) &&
                (repeat && !strcmp(furi_string_get_cstr(temp_str), "RAW")));

        subghz_devices_sleep(device);
        subghz_devices_end(device);
        subghz_cli_radio_device_power_off();

        furi_hal_power_suppress_charge_exit();

        subghz_transmitter_free(transmitter);

        notification_message(notification, &sequence_blink_stop);
        furi_record_close(RECORD_NOTIFICATION);
    }
    flipper_format_free(fff_data_raw);
    furi_string_free(file_name);
    furi_string_free(temp_str);
    subghz_devices_deinit();

    subghz_environment_reset_keeloq(environment);
    subghz_custom_btns_reset();

    subghz_environment_free(environment);
}

static void subghz_cli_command_print_usage(void) {
    printf("Usage:\r\n");
    printf("subghz <cmd> <args>\r\n");
    printf("Cmd list:\r\n");

    printf(
        "\tchat <frequency:in Hz> <device: 0 - CC1101_INT, 1 - CC1101_EXT>\t - Chat with other Flippers\r\n");
    printf(
        "\ttx <3 byte Key: in hex> <frequency: in Hz> <te: us> <repeat: count> <device: 0 - CC1101_INT, 1 - CC1101_EXT>\t - Transmitting key\r\n");
    printf("\trx <frequency:in Hz> <device: 0 - CC1101_INT, 1 - CC1101_EXT>\t - Receive\r\n");
    printf(
        "\trx_foxden <frequency:in Hz> <device: 0 INT/1 EXT> [preset]\t - Receive (FoxDen framed, serialized .sub per decode)\r\n");
    printf("\tpresets\t - List modulation presets (built-in + setting_user)\r\n");
    printf("\trx_raw <frequency:in Hz>\t - Receive RAW\r\n");
    printf("\tdecode_raw <file_name: path_RAW_file>\t - Testing\r\n");
    printf(
        "\ttx_from_file <file_name: path_file> <repeat: count> <device: 0 - CC1101_INT, 1 - CC1101_EXT>\t - Transmitting from file\r\n");

    if(furi_hal_rtc_is_flag_set(FuriHalRtcFlagDebug)) {
        printf("\r\n");
        printf("  debug cmd:\r\n");
        printf("\ttx_carrier <frequency:in Hz>\t - Transmitting carrier\r\n");
        printf("\trx_carrier <frequency:in Hz>\t - Receive carrier\r\n");
        printf(
            "\tencrypt_keeloq <path_decrypted_file> <path_encrypted_file> <IV:16 bytes in hex>\t - Encrypt keeloq manufacture keys\r\n");
        printf(
            "\tencrypt_raw <path_decrypted_file> <path_encrypted_file> <IV:16 bytes in hex>\t - Encrypt RAW data\r\n");
    }
}

#ifdef FURI_DEBUG
static void subghz_cli_command_encrypt_keeloq(PipeSide* pipe, FuriString* args) {
    UNUSED(pipe);
    uint8_t iv[16];

    FuriString* source = furi_string_alloc();
    FuriString* destination = furi_string_alloc();

    SubGhzKeystore* keystore = subghz_keystore_alloc();

    do {
        if(!args_read_string_and_trim(args, source)) {
            subghz_cli_command_print_usage();
            break;
        }

        if(!args_read_string_and_trim(args, destination)) {
            subghz_cli_command_print_usage();
            break;
        }

        if(!args_read_hex_bytes(args, iv, 16)) {
            subghz_cli_command_print_usage();
            break;
        }

        if(!subghz_keystore_load(keystore, furi_string_get_cstr(source))) {
            printf("Failed to load Keystore");
            break;
        }

        if(!subghz_keystore_save(keystore, furi_string_get_cstr(destination), iv)) {
            printf("Failed to save Keystore");
            break;
        }
    } while(false);

    subghz_keystore_free(keystore);
    furi_string_free(destination);
    furi_string_free(source);
}

static void subghz_cli_command_encrypt_raw(PipeSide* pipe, FuriString* args) {
    UNUSED(pipe);
    uint8_t iv[16];

    FuriString* source = furi_string_alloc();
    FuriString* destination = furi_string_alloc();

    do {
        if(!args_read_string_and_trim(args, source)) {
            subghz_cli_command_print_usage();
            break;
        }

        if(!args_read_string_and_trim(args, destination)) {
            subghz_cli_command_print_usage();
            break;
        }

        if(!args_read_hex_bytes(args, iv, 16)) {
            subghz_cli_command_print_usage();
            break;
        }

        if(!subghz_keystore_raw_encrypted_save(
               furi_string_get_cstr(source), furi_string_get_cstr(destination), iv)) {
            printf("Failed to save Keystore");
            break;
        }

    } while(false);

    furi_string_free(destination);
    furi_string_free(source);
}
#endif

static void subghz_cli_command_chat(PipeSide* pipe, FuriString* args) {
    uint32_t frequency = 433920000;
    uint32_t device_ind = 0;

    if(furi_string_size(args)) {
        char* args_cstr = (char*)furi_string_get_cstr(args);
        StrintParseError parse_err = StrintParseNoError;
        parse_err |= strint_to_uint32(args_cstr, &args_cstr, &frequency, 10);
        parse_err |= strint_to_uint32(args_cstr, &args_cstr, &device_ind, 10);
        if(parse_err) {
            cli_print_usage(
                "subghz chat",
                "<Frequency: in Hz> <Device: 0 - CC1101_INT, 1 - CC1101_EXT>",
                furi_string_get_cstr(args));
            return;
        }
    }
    subghz_devices_init();
    const SubGhzDevice* device = subghz_cli_command_get_device(&device_ind);
    if(!subghz_devices_is_frequency_valid(device, frequency)) {
        printf(
            "Frequency must be in " SUBGHZ_FREQUENCY_RANGE_STR " range, not %lu\r\n", frequency);
        subghz_devices_deinit();
        subghz_cli_radio_device_power_off();
        return;
    }

    if(!furi_hal_subghz_is_tx_allowed(frequency)) {
        printf(
            "In your settings, only reception on this frequency (%lu) is allowed,\r\n"
            "the actual operation of the application is not possible\r\n ",
            frequency);
        return;
    }

    SubGhzChatWorker* subghz_chat = subghz_chat_worker_alloc(pipe);

    if(!subghz_chat_worker_start(subghz_chat, device, frequency)) {
        printf("Startup error SubGhzChatWorker\r\n");

        if(subghz_chat_worker_is_running(subghz_chat)) {
            subghz_chat_worker_stop(subghz_chat);
            subghz_chat_worker_free(subghz_chat);
        }
        return;
    }

    printf("Receiving at frequency %lu Hz\r\n", frequency);
    printf("Press CTRL+C to stop\r\n");

    furi_hal_power_suppress_charge_enter();

    size_t message_max_len = 64;
    uint8_t message[64] = {0};
    FuriString* input = furi_string_alloc();
    FuriString* name = furi_string_alloc();
    FuriString* output = furi_string_alloc();
    FuriString* sysmsg = furi_string_alloc();
    bool exit = false;
    SubGhzChatEvent chat_event;

    NotificationApp* notification = furi_record_open(RECORD_NOTIFICATION);

    furi_string_printf(name, "\033[0;33m%s\033[0m: ", furi_hal_version_get_name_ptr());
    furi_string_set(input, name);
    printf("%s", furi_string_get_cstr(input));
    fflush(stdout);

    while(!exit) {
        chat_event = subghz_chat_worker_get_event_chat(subghz_chat);
        switch(chat_event.event) {
        case SubGhzChatEventInputData:
            if(chat_event.c == CliKeyETX) {
                printf("\r\n");
                chat_event.event = SubGhzChatEventUserExit;
                subghz_chat_worker_put_event_chat(subghz_chat, &chat_event);
                break;
            } else if((chat_event.c == CliKeyBackspace) || (chat_event.c == CliKeyDEL)) {
                size_t len = furi_string_utf8_length(input);
                if(len > furi_string_utf8_length(name)) {
                    printf("%s", "\e[D\e[1P");
                    fflush(stdout);

                    const char* str = furi_string_get_cstr(input);
                    size_t size = 0;
                    FuriStringUTF8State s = FuriStringUTF8StateStarting;
                    FuriStringUnicodeValue u = 0;
                    furi_string_reset(sysmsg);
                    while(*str) {
                        furi_string_utf8_decode(*str, &s, &u);
                        if((s == FuriStringUTF8StateError) || s == FuriStringUTF8StateStarting) {
                            furi_string_utf8_push(sysmsg, u);
                            if(++size >= len - 1) break;
                            s = FuriStringUTF8StateStarting;
                        }
                        str++;
                    }
                    furi_string_set(input, sysmsg);
                }
            } else if(chat_event.c == CliKeyCR) {
                printf("\r\n");
                furi_string_push_back(input, '\r');
                furi_string_push_back(input, '\n');
                while(!subghz_chat_worker_write(
                    subghz_chat,
                    (uint8_t*)furi_string_get_cstr(input),
                    strlen(furi_string_get_cstr(input)))) {
                    furi_delay_ms(10);
                }

                furi_string_printf(input, "%s", furi_string_get_cstr(name));
                printf("%s", furi_string_get_cstr(input));
                fflush(stdout);
            } else if(chat_event.c == CliKeyLF) {

            } else {
                putc(chat_event.c, stdout);
                fflush(stdout);
                furi_string_push_back(input, chat_event.c);
                break;
            case SubGhzChatEventRXData:
                do {
                    memset(message, 0x00, message_max_len);
                    size_t len = subghz_chat_worker_read(subghz_chat, message, message_max_len);
                    for(size_t i = 0; i < len; i++) {
                        furi_string_push_back(output, message[i]);
                        if(message[i] == '\n') {
                            printf("\r");
                            for(uint8_t i = 0; i < 80; i++) {
                                printf(" ");
                            }
                            printf("\r %s", furi_string_get_cstr(output));
                            printf("%s", furi_string_get_cstr(input));
                            fflush(stdout);
                            furi_string_reset(output);
                        }
                    }
                } while(subghz_chat_worker_available(subghz_chat));
                break;
            case SubGhzChatEventNewMessage:
                notification_message(notification, &sequence_single_vibro);
                break;
            case SubGhzChatEventUserEntrance:
                furi_string_printf(
                    sysmsg,
                    "\033[0;34m%s joined chat.\033[0m\r\n",
                    furi_hal_version_get_name_ptr());
                subghz_chat_worker_write(
                    subghz_chat,
                    (uint8_t*)furi_string_get_cstr(sysmsg),
                    strlen(furi_string_get_cstr(sysmsg)));
                break;
            case SubGhzChatEventUserExit:
                furi_string_printf(
                    sysmsg, "\033[0;31m%s left chat.\033[0m\r\n", furi_hal_version_get_name_ptr());
                subghz_chat_worker_write(
                    subghz_chat,
                    (uint8_t*)furi_string_get_cstr(sysmsg),
                    strlen(furi_string_get_cstr(sysmsg)));
                furi_delay_ms(10);
                exit = true;
                break;
            default:
                FURI_LOG_W("SubGhzChat", "Error event");
                break;
            }
        }
        if(cli_is_pipe_broken_or_is_etx_next_char(pipe)) {
            printf("\r\n");
            chat_event.event = SubGhzChatEventUserExit;
            subghz_chat_worker_put_event_chat(subghz_chat, &chat_event);
        }
    }

    furi_string_free(input);
    furi_string_free(name);
    furi_string_free(output);
    furi_string_free(sysmsg);

    subghz_devices_deinit();
    subghz_cli_radio_device_power_off();

    furi_hal_power_suppress_charge_exit();
    furi_record_close(RECORD_NOTIFICATION);

    if(subghz_chat_worker_is_running(subghz_chat)) {
        subghz_chat_worker_stop(subghz_chat);
        subghz_chat_worker_free(subghz_chat);
    }
    printf("\r\nExit chat\r\n");
}

static void execute(PipeSide* pipe, FuriString* args, void* context) {
    FuriString* cmd;
    cmd = furi_string_alloc();

    do {
        if(!args_read_string_and_trim(args, cmd)) {
            subghz_cli_command_print_usage();
            break;
        }

        if(furi_string_cmp_str(cmd, "chat") == 0) {
            subghz_cli_command_chat(pipe, args);
            break;
        }

        if(furi_string_cmp_str(cmd, "tx") == 0) {
            subghz_cli_command_tx(pipe, args, context);
            break;
        }

        if(furi_string_cmp_str(cmd, "rx") == 0) {
            subghz_cli_command_rx(pipe, args, context);
            break;
        }

        if(furi_string_cmp_str(cmd, "rx_foxden") == 0) {
            subghz_cli_command_rx_foxden(pipe, args, context);
            break;
        }

        if(furi_string_cmp_str(cmd, "presets") == 0) {
            subghz_cli_command_presets(pipe, args, context);
            break;
        }

        if(furi_string_cmp_str(cmd, "rx_raw") == 0) {
            subghz_cli_command_rx_raw(pipe, args, context);
            break;
        }

        if(furi_string_cmp_str(cmd, "rx_raw_foxden") == 0) {
            subghz_cli_command_rx_raw_foxden(pipe, args, context);
            break;
        }

        if(furi_string_cmp_str(cmd, "decode_raw") == 0) {
            subghz_cli_command_decode_raw(pipe, args, context);
            break;
        }

        if(furi_string_cmp_str(cmd, "tx_from_file") == 0) {
            subghz_cli_command_tx_from_file(pipe, args, context);
            break;
        }

#ifdef FURI_DEBUG
        if(furi_string_cmp_str(cmd, "encrypt_keeloq") == 0) {
            subghz_cli_command_encrypt_keeloq(pipe, args);
            break;
        }

        if(furi_string_cmp_str(cmd, "encrypt_raw") == 0) {
            subghz_cli_command_encrypt_raw(pipe, args);
            break;
        }

        if(furi_string_cmp_str(cmd, "tx_carrier") == 0) {
            subghz_cli_command_tx_carrier(pipe, args, context);
            break;
        }

        if(furi_string_cmp_str(cmd, "rx_carrier") == 0) {
            subghz_cli_command_rx_carrier(pipe, args, context);
            break;
        }
#endif

        subghz_cli_command_print_usage();
    } while(false);

    furi_string_free(cmd);
}

CLI_COMMAND_INTERFACE(subghz, execute, CliCommandFlagDefault, 2048, CLI_APPID);
