#include <furi.h>
#include <gui/gui.h>
#include <gui/view_port.h>
#include <input/input.h>
#include <toolbox/pipe.h>
#include <toolbox/cli/shell/cli_shell.h>
#include <toolbox/cli/cli_registry.h>

#include "applications/services/bt/bt_service/bt.h"
#include "applications/services/cli/cli.h"
#include "applications/services/rpc/rpc_app.h"
#include "applications/services/notification/notification.h"
#include "applications/services/notification/notification_messages.h"

#define TAG "FoxBleCli"

#define FOX_BLE_CLI_BUF_SIZE  1024
#define FOX_BLE_CLI_TX_CHUNK  64
#define FOX_BLE_CLI_TX_RETRY  100

typedef enum {
    FoxBleCliExitBack,
    FoxBleCliExitRpc,
    FoxBleCliExitDisconnect,
} FoxBleCliExit;

typedef struct {
    FuriEventLoop* event_loop;
    FuriMessageQueue* exit_queue;

    Gui* gui;
    ViewPort* view_port;

    Bt* bt;
    CliRegistry* registry;

    PipeSide* own_pipe;
    PipeSide* shell_pipe;
    CliShell* shell;
    FuriStreamBuffer* rx_stream;

    RpcAppSystem* rpc_ctx;
} FoxBleCli;

static void fox_ble_cli_request_exit(FoxBleCli* app, FoxBleCliExit reason) {
    furi_message_queue_put(app->exit_queue, &reason, 0);
}

static void fox_ble_cli_exit_queue_callback(FuriEventLoopObject* object, void* context) {
    FoxBleCli* app = context;
    FoxBleCliExit reason;
    furi_check(furi_message_queue_get(object, &reason, 0) == FuriStatusOk);
    furi_event_loop_stop(app->event_loop);
}

static void fox_ble_cli_custom_data_rx(uint8_t* data, uint16_t size, void* context) {
    FoxBleCli* app = context;
    if(!app->rx_stream || size == 0) {
        return;
    }
    furi_stream_buffer_send(app->rx_stream, data, size, 0);
}

static void fox_ble_cli_rx_stream_callback(FuriEventLoopObject* object, void* context) {
    UNUSED(object);
    FoxBleCli* app = context;
    uint8_t buf[FOX_BLE_CLI_TX_CHUNK];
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
        pipe_send(app->own_pipe, buf, length);
    }
}

static void fox_ble_cli_data_from_shell(PipeSide* pipe, void* context) {
    UNUSED(pipe);
    FoxBleCli* app = context;
    uint8_t buf[FOX_BLE_CLI_TX_CHUNK];
    size_t available;
    while((available = pipe_bytes_available(app->own_pipe)) > 0) {
        size_t chunk = available < sizeof(buf) ? available : sizeof(buf);
        size_t length = pipe_receive(app->own_pipe, buf, chunk);
        if(length == 0) {
            break;
        }
        for(uint8_t attempt = 0; attempt < FOX_BLE_CLI_TX_RETRY; attempt++) {
            if(bt_custom_data_tx(app->bt, buf, (uint16_t)length)) {
                break;
            }
            if(!bt_is_connected(app->bt)) {
                return;
            }
            furi_delay_ms(2);
        }
    }
}

static void fox_ble_cli_rpc_callback(const RpcAppSystemEvent* event, void* context) {
    FoxBleCli* app = context;
    if(event->type == RpcAppEventTypeAppExit) {
        rpc_system_app_confirm(app->rpc_ctx, true);
        fox_ble_cli_request_exit(app, FoxBleCliExitRpc);
    } else {
        rpc_system_app_confirm(app->rpc_ctx, false);
    }
}

static void fox_ble_cli_bt_status_callback(BtStatus status, void* context) {
    FoxBleCli* app = context;
    if(status != BtStatusConnected) {
        fox_ble_cli_request_exit(app, FoxBleCliExitDisconnect);
    }
}

static void fox_ble_cli_draw_callback(Canvas* canvas, void* context) {
    UNUSED(context);
    canvas_clear(canvas);
    canvas_set_font(canvas, FontPrimary);
    canvas_draw_str_aligned(canvas, 64, 22, AlignCenter, AlignCenter, "BLE CLI active");
    canvas_set_font(canvas, FontSecondary);
    canvas_draw_str_aligned(canvas, 64, 40, AlignCenter, AlignCenter, "Serving the FoxDen CLI tab");
    canvas_draw_str_aligned(canvas, 64, 52, AlignCenter, AlignCenter, "Back to stop");
}

static void fox_ble_cli_input_callback(InputEvent* input, void* context) {
    FoxBleCli* app = context;
    if(input->type == InputTypeShort && input->key == InputKeyBack) {
        fox_ble_cli_request_exit(app, FoxBleCliExitBack);
    }
}

static const CliCommandExternalConfig fox_ble_cli_ext_config = {
    .search_directory = "/ext/apps_data/cli/plugins",
    .fal_prefix = "cli_",
    .appid = "cli",
};

static const NotificationSequence fox_ble_cli_blink_seq = {
    &message_green_255,
    &message_delay_50,
    &message_green_0,
    &message_delay_50,
    &message_green_255,
    &message_delay_50,
    &message_green_0,
    NULL,
};

static void fox_ble_cli_blink_cmd(PipeSide* pipe, FuriString* args, void* context) {
    UNUSED(pipe);
    UNUSED(args);
    UNUSED(context);
    NotificationApp* notifications = furi_record_open(RECORD_NOTIFICATION);
    notification_message(notifications, &fox_ble_cli_blink_seq);
    furi_record_close(RECORD_NOTIFICATION);
}

static void fox_ble_cli_motd(void* context) {
    UNUSED(context);
}

int32_t fox_ble_cli_app(void* p) {
    FoxBleCli* app = malloc(sizeof(FoxBleCli));
    memset(app, 0, sizeof(FoxBleCli));

    app->event_loop = furi_event_loop_alloc();
    app->exit_queue = furi_message_queue_alloc(4, sizeof(FoxBleCliExit));
    furi_event_loop_subscribe_message_queue(
        app->event_loop,
        app->exit_queue,
        FuriEventLoopEventIn,
        fox_ble_cli_exit_queue_callback,
        app);

    app->bt = furi_record_open(RECORD_BT);
    app->registry = furi_record_open(RECORD_CLI);
    cli_registry_add_command(
        app->registry, "foxblink", CliCommandFlagParallelSafe, fox_ble_cli_blink_cmd, app);

    PipeSideBundle bundle = pipe_alloc(FOX_BLE_CLI_BUF_SIZE, 1);
    app->own_pipe = bundle.alices_side;
    app->shell_pipe = bundle.bobs_side;
    pipe_attach_to_event_loop(app->own_pipe, app->event_loop);
    pipe_set_callback_context(app->own_pipe, app);
    pipe_set_data_arrived_callback(
        app->own_pipe, fox_ble_cli_data_from_shell, FuriEventLoopEventFlagEdge);

    app->rx_stream = furi_stream_buffer_alloc(FOX_BLE_CLI_BUF_SIZE, 1);
    furi_event_loop_subscribe_stream_buffer(
        app->event_loop,
        app->rx_stream,
        FuriEventLoopEventIn,
        fox_ble_cli_rx_stream_callback,
        app);

    app->shell = cli_shell_alloc(
        fox_ble_cli_motd, NULL, app->shell_pipe, app->registry, &fox_ble_cli_ext_config);
    cli_shell_start(app->shell);

    app->gui = furi_record_open(RECORD_GUI);
    app->view_port = view_port_alloc();
    view_port_draw_callback_set(app->view_port, fox_ble_cli_draw_callback, app);
    view_port_input_callback_set(app->view_port, fox_ble_cli_input_callback, app);
    gui_add_view_port(app->gui, app->view_port, GuiLayerFullscreen);

    bt_set_custom_data_callback(app->bt, fox_ble_cli_custom_data_rx, app);
    bt_set_status_changed_callback(app->bt, fox_ble_cli_bt_status_callback, app);

    const char* args = (const char*)p;
    uint32_t rpc_ctx = 0;
    if(args && sscanf(args, "RPC %lX", &rpc_ctx) == 1) {
        app->rpc_ctx = (RpcAppSystem*)rpc_ctx;
        rpc_system_app_set_callback(app->rpc_ctx, fox_ble_cli_rpc_callback, app);
    }

    furi_event_loop_run(app->event_loop);

    bt_set_custom_data_callback(app->bt, NULL, NULL);
    bt_set_status_changed_callback(app->bt, NULL, NULL);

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
    free(app);

    return 0;
}
