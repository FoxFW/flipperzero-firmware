#include "esp_at.h"

#include <furi.h>
#include <furi_hal.h>
#include <expansion/expansion.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

#define ESP_AT_RX_BUFFER          2048
#define ESP_AT_RAW_CAPTURE_BUFFER 4096
#define ESP_AT_QUEUE_DEPTH        16
#define FOX_ESP_AT_CAP_MAX        1024

struct EspAt {
    FuriHalSerialHandle* serial;
    bool serial_owned;
    Expansion* expansion;
    FuriStreamBuffer* rx_stream;
    FuriStreamBuffer* raw_capture_stream;
    volatile bool raw_capture_enabled;
    FuriMessageQueue* msg_queue;
    FuriThread* worker;
    volatile bool running;
    char* cap_buf;
    size_t cap_len;
    bool cap_overflow;
    EspAtCaptureCb capture_cb;
    void* capture_ctx;
};

static void esp_at_rx_callback(FuriHalSerialHandle* handle, FuriHalSerialRxEvent event, void* context) {
    EspAt* esp_at = context;
    if(esp_at == NULL) return;
    if(event == FuriHalSerialRxEventData) {
        uint8_t byte = furi_hal_serial_async_rx(handle);
        if(esp_at->rx_stream != NULL) {
            furi_stream_buffer_send(esp_at->rx_stream, &byte, 1, 0);
        }
        if(esp_at->raw_capture_enabled && esp_at->raw_capture_stream != NULL) {
            furi_stream_buffer_send(esp_at->raw_capture_stream, &byte, 1, 0);
        }
    }
}

static void esp_at_emit_line(EspAt* esp_at, const char* text, size_t length) {
    if(esp_at == NULL || esp_at->msg_queue == NULL) return;
    if(length == 0) return;
    EspAtMsg msg;
    memset(&msg, 0, sizeof(msg));
    size_t copy_len = length < (ESP_AT_LINE_MAX - 1) ? length : (ESP_AT_LINE_MAX - 1);
    memcpy(msg.line, text, copy_len);
    msg.line[copy_len] = '\0';
    furi_message_queue_put(esp_at->msg_queue, &msg, 0);
}

static int32_t esp_at_worker(void* context) {
    EspAt* esp_at = context;
    if(esp_at == NULL) return -1;

    char line[ESP_AT_LINE_MAX];
    size_t line_len = 0;

    while(esp_at->running) {
        uint8_t byte;
        if(esp_at->rx_stream == NULL) {
            furi_delay_ms(100);
            continue;
        }
        size_t got = furi_stream_buffer_receive(esp_at->rx_stream, &byte, 1, 100);
        if(got == 0) continue;

        if(byte == '\n') {
            size_t n = line_len;
            if(n > 0 && line[n - 1] == '\r') n--;
            esp_at_emit_line(esp_at, line, n);
            line_len = 0;

            if(esp_at->cap_buf != NULL) {
                size_t m = esp_at->cap_len;
                if(m > 0 && esp_at->cap_buf[m - 1] == '\r') m--;
                esp_at->cap_buf[m] = '\0';
                if(!esp_at->cap_overflow && m >= 7 &&
                   strncmp(esp_at->cap_buf, "WPA*0", 5) == 0 && esp_at->capture_cb != NULL) {
                    esp_at->capture_cb(esp_at->capture_ctx, esp_at->cap_buf);
                }
                esp_at->cap_len = 0;
                esp_at->cap_overflow = false;
            }
        } else {
            if(esp_at->cap_buf != NULL) {
                if(esp_at->cap_len < FOX_ESP_AT_CAP_MAX - 1) {
                    esp_at->cap_buf[esp_at->cap_len++] = (char)byte;
                } else {
                    esp_at->cap_overflow = true;
                }
            }

            if(line_len < ESP_AT_LINE_MAX - 1) {
                line[line_len++] = (char)byte;
            } else {
                esp_at_emit_line(esp_at, line, line_len);
                line_len = 0;
                line[line_len++] = (char)byte;
            }
        }
    }

    return 0;
}

static FuriHalBus esp_at_bus_for_serial(FuriHalSerialId serial_id) {
    return serial_id == FuriHalSerialIdUsart ? FuriHalBusUSART1 : FuriHalBusLPUART1;
}

EspAt* esp_at_alloc(FuriHalSerialId serial_id, uint32_t baud_rate) {
    Expansion* expansion = furi_record_open(RECORD_EXPANSION);
    if(expansion == NULL) {
        furi_record_close(RECORD_EXPANSION);
        return NULL;
    }
    expansion_disable(expansion);

    FuriHalSerialHandle* handle = furi_hal_serial_control_acquire(serial_id);
    if(handle == NULL) {
        expansion_enable(expansion);
        furi_record_close(RECORD_EXPANSION);
        return NULL;
    }

    EspAt* esp_at = malloc(sizeof(EspAt));
    if(esp_at == NULL) {
        furi_hal_serial_control_release(handle);
        expansion_enable(expansion);
        furi_record_close(RECORD_EXPANSION);
        return NULL;
    }
    memset(esp_at, 0, sizeof(EspAt));

    esp_at->rx_stream = furi_stream_buffer_alloc(ESP_AT_RX_BUFFER, 1);
    esp_at->raw_capture_stream = furi_stream_buffer_alloc(ESP_AT_RAW_CAPTURE_BUFFER, 1);
    esp_at->msg_queue = furi_message_queue_alloc(ESP_AT_QUEUE_DEPTH, sizeof(EspAtMsg));

    if(esp_at->rx_stream == NULL || esp_at->raw_capture_stream == NULL ||
       esp_at->msg_queue == NULL) {
        if(esp_at->rx_stream != NULL) furi_stream_buffer_free(esp_at->rx_stream);
        if(esp_at->raw_capture_stream != NULL) furi_stream_buffer_free(esp_at->raw_capture_stream);
        if(esp_at->msg_queue != NULL) furi_message_queue_free(esp_at->msg_queue);
        free(esp_at);
        furi_hal_serial_control_release(handle);
        expansion_enable(expansion);
        furi_record_close(RECORD_EXPANSION);
        return NULL;
    }

    esp_at->raw_capture_enabled = false;
    esp_at->running = true;
    esp_at->serial = handle;
    esp_at->expansion = expansion;
    esp_at->cap_buf = malloc(FOX_ESP_AT_CAP_MAX);

    esp_at->serial_owned = !furi_hal_bus_is_enabled(esp_at_bus_for_serial(serial_id));
    if(esp_at->serial_owned) {
        furi_hal_serial_init(esp_at->serial, baud_rate);
    }
    furi_hal_serial_set_br(esp_at->serial, baud_rate);
    furi_hal_serial_async_rx_start(esp_at->serial, esp_at_rx_callback, esp_at, false);

    esp_at->worker = furi_thread_alloc_ex("EspAtWorker", 2560, esp_at_worker, esp_at);
    if(esp_at->worker == NULL) {
        furi_hal_serial_async_rx_stop(esp_at->serial);
        if(esp_at->serial_owned) furi_hal_serial_deinit(esp_at->serial);
        furi_hal_serial_control_release(esp_at->serial);
        expansion_enable(esp_at->expansion);
        furi_record_close(RECORD_EXPANSION);
        furi_stream_buffer_free(esp_at->rx_stream);
        furi_stream_buffer_free(esp_at->raw_capture_stream);
        furi_message_queue_free(esp_at->msg_queue);
        if(esp_at->cap_buf != NULL) free(esp_at->cap_buf);
        free(esp_at);
        return NULL;
    }
    furi_thread_start(esp_at->worker);

    return esp_at;
}

void esp_at_free(EspAt* esp_at) {
    if(esp_at == NULL) return;

    esp_at->running = false;
    if(esp_at->worker != NULL) {
        furi_thread_join(esp_at->worker);
        furi_thread_free(esp_at->worker);
    }

    if(esp_at->serial != NULL) {

        furi_hal_serial_async_rx_stop(esp_at->serial);
        if(esp_at->serial_owned) {
            furi_hal_serial_deinit(esp_at->serial);
        }
        furi_hal_serial_control_release(esp_at->serial);
    }

    if(esp_at->expansion != NULL) {
        expansion_enable(esp_at->expansion);
        furi_record_close(RECORD_EXPANSION);
    }

    furi_kernel_lock();
    if(esp_at->rx_stream != NULL) furi_stream_buffer_free(esp_at->rx_stream);
    if(esp_at->raw_capture_stream != NULL) furi_stream_buffer_free(esp_at->raw_capture_stream);
    if(esp_at->msg_queue != NULL) furi_message_queue_free(esp_at->msg_queue);
    if(esp_at->cap_buf != NULL) free(esp_at->cap_buf);
    free(esp_at);
    furi_kernel_unlock();
}

void esp_at_set_capture_cb(EspAt* esp_at, EspAtCaptureCb cb, void* ctx) {
    if(esp_at == NULL) return;
    esp_at->capture_cb = cb;
    esp_at->capture_ctx = ctx;
}

void esp_at_raw_capture_start(EspAt* esp_at) {
    if(esp_at == NULL || esp_at->raw_capture_stream == NULL) return;
    uint8_t discard;
    while(furi_stream_buffer_receive(esp_at->raw_capture_stream, &discard, 1, 0) > 0) {
    }
    esp_at->raw_capture_enabled = true;
}

size_t esp_at_raw_capture_read(EspAt* esp_at, uint8_t* out, size_t out_capacity, uint32_t timeout_ms) {
    if(esp_at == NULL || esp_at->raw_capture_stream == NULL || out == NULL || out_capacity == 0) {
        return 0;
    }
    return furi_stream_buffer_receive(esp_at->raw_capture_stream, out, out_capacity, timeout_ms);
}

void esp_at_send(EspAt* esp_at, const char* command) {
    if(esp_at == NULL || esp_at->serial == NULL || command == NULL) return;
    furi_hal_serial_tx(esp_at->serial, (const uint8_t*)command, strlen(command));
    furi_hal_serial_tx(esp_at->serial, (const uint8_t*)"\r\n", 2);
}

bool esp_at_receive(EspAt* esp_at, EspAtMsg* msg, uint32_t timeout_ms) {
    if(esp_at == NULL || esp_at->msg_queue == NULL || msg == NULL) return false;
    return furi_message_queue_get(esp_at->msg_queue, msg, timeout_ms) == FuriStatusOk;
}
