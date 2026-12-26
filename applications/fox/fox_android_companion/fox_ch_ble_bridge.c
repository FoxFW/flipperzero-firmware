#include "fox_ch_ble_bridge.h"

#include <furi.h>
#include <gui/gui.h>
#include <gui/view_port.h>
#include <input/input.h>
#include <toolbox/pipe.h>
#include <toolbox/cli/shell/cli_shell.h>
#include <toolbox/cli/cli_registry.h>
#include <stdio.h>
#include <string.h>

#include "applications/services/bt/bt_service/bt.h"
#include "applications/services/cli/cli.h"
#include "applications/services/rpc/rpc_app.h"
#include "applications/services/notification/notification.h"
#include "applications/services/notification/notification_messages.h"

#define TAG "FoxBleBridge"

#define FOX_BRIDGE_BUF_SIZE     1024
#define FOX_BRIDGE_TX_CHUNK     64
#define FOX_BRIDGE_TX_RETRY     100
#define FOX_BRIDGE_STATUS_MS    500
#define FOX_BRIDGE_LAST_CMD_LEN 22

typedef enum {
    FoxBridgeExitBack,
    FoxBridgeExitRpc,
    FoxBridgeExitDisconnect,
} FoxBridgeExit;

typedef struct {
    FuriEventLoop* event_loop;
    FuriMessageQueue* exit_queue;
    FuriEventLoopTimer* status_timer;

    Gui* gui;
    ViewPort* view_port;

    Bt* bt;
    CliRegistry* registry;

    PipeSide* own_pipe;
    PipeSide* shell_pipe;
    CliShell* shell;
    FuriStreamBuffer* rx_stream;

    RpcAppSystem* rpc_ctx;

    FuriMutex* status_mutex;
    uint32_t start_tick;
    uint32_t rx_bytes;
    uint32_t tx_bytes;
    uint8_t heartbeat;
    char line_acc[FOX_BRIDGE_LAST_CMD_LEN + 1];
    size_t line_len;
    char last_cmd[FOX_BRIDGE_LAST_CMD_LEN + 1];
} FoxBridge;

static void fox_bridge_request_exit(FoxBridge* app, FoxBridgeExit reason) {
    furi_message_queue_put(app->exit_queue, &reason, 0);
}

static void fox_bridge_exit_queue_callback(FuriEventLoopObject* object, void* context) {
    FoxBridge* app = context;
    FoxBridgeExit reason;
    furi_check(furi_message_queue_get(object, &reason, 0) == FuriStatusOk);
    furi_event_loop_stop(app->event_loop);
}

static void fox_bridge_custom_data_rx(uint8_t* data, uint16_t size, void* context) {
    FoxBridge* app = context;
    if(!app->rx_stream || size == 0) {
        return;
    }
    furi_stream_buffer_send(app->rx_stream, data, size, 0);
}

static void fox_bridge_track_line(FoxBridge* app, const uint8_t* buf, size_t length) {
    for(size_t i = 0; i < length; i++) {
        char c = (char)buf[i];
        if(c == '\r' || c == '\n') {
            if(app->line_len > 0) {
                app->line_acc[app->line_len] = '\0';
                furi_mutex_acquire(app->status_mutex, FuriWaitForever);
                strlcpy(app->last_cmd, app->line_acc, sizeof(app->last_cmd));
                furi_mutex_release(app->status_mutex);
                app->line_len = 0;
            }
        } else if(c >= 0x20 && c < 0x7F && app->line_len < FOX_BRIDGE_LAST_CMD_LEN) {
            app->line_acc[app->line_len++] = c;
        }
    }
}

static void fox_bridge_rx_stream_callback(FuriEventLoopObject* object, void* context) {
    UNUSED(object);
    FoxBridge* app = context;
    uint8_t buf[FOX_BRIDGE_TX_CHUNK];
    for(;;) {
        size_t space = pipe_spaces_available(app->own_pipe);
        if(space == 0) {
            break;
        }
        size_t want = space < sizeof(buf) ? space : sizeof(buf);
        size_t length = furi_stream_buffer_receive(app->rx_stream, buf, want, 0);
        if(length == 0) {
            break;
        }
        app->rx_bytes += length;
        fox_bridge_track_line(app, buf, length);
        pipe_send(app->own_pipe, buf, length);
    }
}

static void fox_bridge_data_from_shell(PipeSide* pipe, void* context) {
    UNUSED(pipe);
    FoxBridge* app = context;
    uint8_t buf[FOX_BRIDGE_TX_CHUNK];
    size_t available;
    while((available = pipe_bytes_available(app->own_pipe)) > 0) {
        size_t chunk = available < sizeof(buf) ? available : sizeof(buf);
        size_t length = pipe_receive(app->own_pipe, buf, chunk);
        if(length == 0) {
            break;
        }
        for(uint8_t attempt = 0; attempt < FOX_BRIDGE_TX_RETRY; attempt++) {
            if(bt_custom_data_tx(app->bt, buf, (uint16_t)length)) {
                app->tx_bytes += length;
                break;
            }
            if(!bt_is_connected(app->bt)) {
                return;
            }
            furi_delay_ms(2);
        }
    }
}

static void fox_bridge_rpc_callback(const RpcAppSystemEvent* event, void* context) {
    FoxBridge* app = context;
    if(event->type == RpcAppEventTypeAppExit) {
        rpc_system_app_confirm(app->rpc_ctx, true);
        fox_bridge_request_exit(app, FoxBridgeExitRpc);
    } else {
        rpc_system_app_confirm(app->rpc_ctx, false);
    }
}

static void fox_bridge_bt_status_callback(BtStatus status, void* context) {
    FoxBridge* app = context;
    if(status != BtStatusConnected) {
        fox_bridge_request_exit(app, FoxBridgeExitDisconnect);
    }
}

static void fox_bridge_format_bytes(char* out, size_t out_size, uint32_t bytes) {
    if(bytes < 10000) {
        snprintf(out, out_size, "%luB", (unsigned long)bytes);
    } else if(bytes < 10000000) {
        snprintf(out, out_size, "%luK", (unsigned long)(bytes / 1024));
    } else {
        snprintf(out, out_size, "%luM", (unsigned long)(bytes / (1024 * 1024)));
    }
}

static void fox_bridge_draw_callback(Canvas* canvas, void* context) {
    FoxBridge* app = context;
    char line[40];
    char rx[12];
    char tx[12];
    char last[FOX_BRIDGE_LAST_CMD_LEN + 1];

    furi_mutex_acquire(app->status_mutex, FuriWaitForever);
    strlcpy(last, app->last_cmd, sizeof(last));
    furi_mutex_release(app->status_mutex);

    bool connected = bt_is_connected(app->bt);
    uint32_t secs = (furi_get_tick() - app->start_tick) / furi_kernel_get_tick_frequency();

    canvas_clear(canvas);
    canvas_set_font(canvas, FontPrimary);
    canvas_draw_str_aligned(canvas, 64, 2, AlignCenter, AlignTop, "Fox Companion");

    canvas_set_font(canvas, FontSecondary);
    snprintf(
        line,
        sizeof(line),
        "FoxDen CLI: %s",
        connected ? "Connected" : "Waiting");
    canvas_draw_str(canvas, 2, 22, line);

    snprintf(
        line,
        sizeof(line),
        "Up %lu:%02lu:%02lu",
        (unsigned long)(secs / 3600),
        (unsigned long)((secs / 60) % 60),
        (unsigned long)(secs % 60));
    canvas_draw_str(canvas, 2, 32, line);

    fox_bridge_format_bytes(rx, sizeof(rx), app->rx_bytes);
    fox_bridge_format_bytes(tx, sizeof(tx), app->tx_bytes);
    snprintf(line, sizeof(line), "In %s  Out %s", rx, tx);
    canvas_draw_str(canvas, 2, 42, line);

    snprintf(line, sizeof(line), "> %s", last[0] ? last : "-");
    canvas_draw_str(canvas, 2, 52, line);

    if(connected && (app->heartbeat & 1)) {
        canvas_draw_disc(canvas, 122, 6, 3);
    } else {
        canvas_draw_circle(canvas, 122, 6, 3);
    }

    canvas_draw_str_aligned(canvas, 64, 63, AlignCenter, AlignBottom, "Back to stop");
}

static void fox_bridge_status_timer_callback(void* context) {
    FoxBridge* app = context;
    app->heartbeat++;
    view_port_update(app->view_port);
}

static void fox_bridge_input_callback(InputEvent* input, void* context) {
    FoxBridge* app = context;
    if(input->type == InputTypeShort && input->key == InputKeyBack) {
        fox_bridge_request_exit(app, FoxBridgeExitBack);
    }
}

static const CliCommandExternalConfig fox_bridge_ext_config = {
    .search_directory = "/ext/apps_data/cli/plugins",
    .fal_prefix = "cli_",
    .appid = "cli",
};

static const NotificationSequence fox_bridge_blink_seq = {
    &message_green_255,
    &message_delay_50,
    &message_green_0,
    &message_delay_50,
    &message_green_255,
    &message_delay_50,
    &message_green_0,
    NULL,
};

static void fox_bridge_blink_cmd(PipeSide* pipe, FuriString* args, void* context) {
    UNUSED(pipe);
    UNUSED(args);
    UNUSED(context);
    NotificationApp* notifications = furi_record_open(RECORD_NOTIFICATION);
    notification_message(notifications, &fox_bridge_blink_seq);
    furi_record_close(RECORD_NOTIFICATION);
}

static void fox_bridge_motd(void* context) {
    UNUSED(context);
}

int32_t fox_companion_ble_bridge(const char* args) {
    FoxBridge* app = malloc(sizeof(FoxBridge));
    memset(app, 0, sizeof(FoxBridge));

    app->status_mutex = furi_mutex_alloc(FuriMutexTypeNormal);
    app->start_tick = furi_get_tick();

    app->event_loop = furi_event_loop_alloc();
    app->exit_queue = furi_message_queue_alloc(4, sizeof(FoxBridgeExit));
    furi_event_loop_subscribe_message_queue(
        app->event_loop,
        app->exit_queue,
        FuriEventLoopEventIn,
        fox_bridge_exit_queue_callback,
        app);

    app->bt = furi_record_open(RECORD_BT);
    app->registry = furi_record_open(RECORD_CLI);
    cli_registry_add_command(
        app->registry, "foxblink", CliCommandFlagParallelSafe, fox_bridge_blink_cmd, app);

    PipeSideBundle bundle = pipe_alloc(FOX_BRIDGE_BUF_SIZE, 1);
    app->own_pipe = bundle.alices_side;
    app->shell_pipe = bundle.bobs_side;
    pipe_attach_to_event_loop(app->own_pipe, app->event_loop);
    pipe_set_callback_context(app->own_pipe, app);
    pipe_set_data_arrived_callback(
        app->own_pipe, fox_bridge_data_from_shell, FuriEventLoopEventFlagEdge);

    app->rx_stream = furi_stream_buffer_alloc(FOX_BRIDGE_BUF_SIZE, 1);
    furi_event_loop_subscribe_stream_buffer(
        app->event_loop,
        app->rx_stream,
        FuriEventLoopEventIn,
        fox_bridge_rx_stream_callback,
        app);

    app->shell = cli_shell_alloc(
        fox_bridge_motd, NULL, app->shell_pipe, app->registry, &fox_bridge_ext_config);
    cli_shell_start(app->shell);

    app->gui = furi_record_open(RECORD_GUI);
    app->view_port = view_port_alloc();
    view_port_draw_callback_set(app->view_port, fox_bridge_draw_callback, app);
    view_port_input_callback_set(app->view_port, fox_bridge_input_callback, app);
    gui_add_view_port(app->gui, app->view_port, GuiLayerFullscreen);

    app->status_timer = furi_event_loop_timer_alloc(
        app->event_loop, fox_bridge_status_timer_callback, FuriEventLoopTimerTypePeriodic, app);
    furi_event_loop_timer_start(app->status_timer, FOX_BRIDGE_STATUS_MS);

    bt_set_custom_data_callback(app->bt, fox_bridge_custom_data_rx, app);
    bt_set_status_changed_callback(app->bt, fox_bridge_bt_status_callback, app);

    uint32_t rpc_ctx = 0;
    if(args && sscanf(args, "RPC %lX", &rpc_ctx) == 1) {
        app->rpc_ctx = (RpcAppSystem*)rpc_ctx;
        rpc_system_app_set_callback(app->rpc_ctx, fox_bridge_rpc_callback, app);
    }

    furi_event_loop_run(app->event_loop);

    bt_set_custom_data_callback(app->bt, NULL, NULL);
    bt_set_status_changed_callback(app->bt, NULL, NULL);

    furi_event_loop_timer_stop(app->status_timer);
    furi_event_loop_timer_free(app->status_timer);

    furi_event_loop_unsubscribe(app->event_loop, app->rx_stream);
    furi_stream_buffer_free(app->rx_stream);
    app->rx_stream = NULL;

    if(app->rpc_ctx) {
        rpc_system_app_set_callback(app->rpc_ctx, NULL, NULL);
        app->rpc_ctx = NULL;
    }

    gui_remove_view_port(app->gui, app->view_port);
    view_port_free(app->view_port);
    furi_record_close(RECORD_GUI);

    pipe_detach_from_event_loop(app->own_pipe);
    pipe_free(app->own_pipe);
    cli_shell_join(app->shell);
    cli_shell_free(app->shell);
    pipe_free(app->shell_pipe);

    cli_registry_delete_command(app->registry, "foxblink");
    furi_record_close(RECORD_CLI);
    furi_record_close(RECORD_BT);

    furi_event_loop_unsubscribe(app->event_loop, app->exit_queue);
    furi_message_queue_free(app->exit_queue);
    furi_event_loop_free(app->event_loop);

    furi_mutex_free(app->status_mutex);
    free(app);

    return 0;
}
