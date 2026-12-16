#include "../cli_main_commands.h"

#include <furi.h>
#include <furi_hal.h>
#include <expansion/expansion.h>
#include <toolbox/pipe.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

#define FOX_ESP32_BRIDGE_BAUD 115200
#define FOX_ESP32_BRIDGE_RX   2048
#define FOX_ESP32_ACCUM       8192

static void fox_esp32_rx_callback(
    FuriHalSerialHandle* handle,
    FuriHalSerialRxEvent event,
    void* ctx) {
    FuriStreamBuffer* rx = ctx;
    if(rx == NULL) return;
    if(event == FuriHalSerialRxEventData) {
        uint8_t byte = furi_hal_serial_async_rx(handle);
        furi_stream_buffer_send(rx, &byte, 1, 0);
    }
}

static void fox_esp32_send_str(PipeSide* pipe, const char* text) {
    pipe_send(pipe, text, strlen(text));
}

static void execute(PipeSide* pipe, FuriString* args, void* context) {
    UNUSED(context);

    const bool rxdump = !furi_string_cmp(args, "rxdump");

    FuriHalSerialId serial_id = FuriHalSerialIdUsart;
    if(!furi_string_cmp(args, "lpuart")) serial_id = FuriHalSerialIdLpuart;
    const FuriHalBus bus =
        (serial_id == FuriHalSerialIdUsart) ? FuriHalBusUSART1 : FuriHalBusLPUART1;

    uint8_t* accum = malloc(FOX_ESP32_ACCUM);
    if(accum == NULL) {
        fox_esp32_send_str(pipe, "ESP32BRIDGE:ERROR mem\r\n");
        return;
    }

    Expansion* expansion = furi_record_open(RECORD_EXPANSION);
    expansion_disable(expansion);

    FuriHalSerialHandle* serial = furi_hal_serial_control_acquire(serial_id);
    if(serial == NULL) {
        fox_esp32_send_str(pipe, "ESP32BRIDGE:ERROR acquire\r\n");
        expansion_enable(expansion);
        furi_record_close(RECORD_EXPANSION);
        free(accum);
        return;
    }

    FuriStreamBuffer* rx = furi_stream_buffer_alloc(FOX_ESP32_BRIDGE_RX, 1);
    if(rx == NULL) {
        furi_hal_serial_control_release(serial);
        expansion_enable(expansion);
        furi_record_close(RECORD_EXPANSION);
        fox_esp32_send_str(pipe, "ESP32BRIDGE:ERROR alloc\r\n");
        free(accum);
        return;
    }

    if(furi_hal_bus_is_enabled(bus)) furi_hal_serial_deinit(serial);
    furi_hal_serial_init(serial, FOX_ESP32_BRIDGE_BAUD);
    furi_hal_serial_set_br(serial, FOX_ESP32_BRIDGE_BAUD);
    furi_hal_serial_async_rx_start(serial, fox_esp32_rx_callback, rx, false);

    fox_esp32_send_str(pipe, rxdump ? "ESP32BRIDGE:READY rxdump\r\n" : "ESP32BRIDGE:READY\r\n");

    uint8_t buf[128];
    size_t accum_len = 0;
    uint32_t rx_total = 0;
    uint32_t last_report = furi_get_tick();
    while(pipe_state(pipe) == PipeStateOpen) {
        size_t avail = pipe_bytes_available(pipe);
        if(avail > 0) {
            size_t n = pipe_receive(pipe, buf, avail < sizeof(buf) ? avail : sizeof(buf));
            size_t forward = 0;
            bool quit = false;
            for(size_t i = 0; i < n; i++) {
                if(buf[i] == 0x03) {
                    quit = true;
                    break;
                }
                forward++;
            }
            if(forward > 0) furi_hal_serial_tx(serial, buf, forward);
            if(quit) break;
        }

        size_t got = furi_stream_buffer_receive(rx, buf, sizeof(buf), 10);
        if(got > 0) {
            if(rxdump) {
                rx_total += got;
            } else {
                if(accum_len + got > FOX_ESP32_ACCUM) {
                    pipe_send(pipe, accum, accum_len);
                    accum_len = 0;
                }
                memcpy(accum + accum_len, buf, got);
                accum_len += got;
            }
        } else if(!rxdump && accum_len > 0) {
            pipe_send(pipe, accum, accum_len);
            accum_len = 0;
        }

        if(rxdump && (furi_get_tick() - last_report) >= furi_ms_to_ticks(500)) {
            last_report = furi_get_tick();
            char line[40];
            int len = snprintf(line, sizeof(line), "[RXDUMP bytes=%lu]\r\n", (unsigned long)rx_total);
            if(len > 0) pipe_send(pipe, line, (size_t)len);
        }
    }

    if(!rxdump && accum_len > 0) pipe_send(pipe, accum, accum_len);

    furi_hal_serial_async_rx_stop(serial);
    furi_hal_serial_deinit(serial);
    furi_hal_serial_control_release(serial);
    expansion_enable(expansion);
    furi_record_close(RECORD_EXPANSION);
    furi_stream_buffer_free(rx);
    free(accum);
}

CLI_COMMAND_INTERFACE(fox_esp32, execute, CliCommandFlagParallelSafe, 4096, CLI_APPID);
