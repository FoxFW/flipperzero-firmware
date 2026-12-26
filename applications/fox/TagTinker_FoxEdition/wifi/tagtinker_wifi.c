#include "tagtinker_wifi.h"
#include "esp_at.h"
#include "gpio_remap_compat.h"

#include <furi.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>

#define ESP_BAUD 115200U

#define TT_CLOUD_BASE_URL "https://tagtinker.jhackerr.workers.dev"

#define STATUS_WAIT_MS      2000
#define STATUS_TRIES        3
#define DL_START_WAIT_MS    20000
#define DL_CHUNK_TIMEOUT_MS 10000
#define DL_POLL_MS          150
#define DL_END_WAIT_MS      3000
#define RENDER_CHUNK        512
#define PLUGIN_BODY_MAX     12288
#define PLUGIN_BODY_UNKNOWN 4096
#define HEAP_MIN_FREE       26000
#define HEAP_MIN_BLOCK      10000
#define HEAP_RESERVE        6000

typedef enum {
    WcCheck,
    WcListPlugins,
    WcRunPlugin,
} WifiCmdType;

typedef struct {
    WifiCmdType type;
    char     id[24];
    uint16_t target_w;
    uint16_t target_h;
    uint8_t  accent;
    uint8_t  n_params;
    char     keys[TT_WIFI_MAX_PARAMS][24];
    char     vals[TT_WIFI_MAX_PARAMS][64];
} WifiCmd;

typedef struct {
    size_t start;
    size_t len;
    char   name[40];
} PluginEntry;

struct TagTinkerWifi {
    EspAt*            esp_at;
    FuriThread*       worker;
    FuriMessageQueue* cmd_queue;
    volatile bool     running;
    volatile bool     cancel;

    TtWifiEventCb cb;
    void*         user;

    WifiCmd  cmd;
    EspAtMsg msg;
    uint8_t  chunk[RENDER_CHUNK];

    char*            body;
    PluginEntry      plugins[TT_WIFI_MAX_PLUGINS];
    volatile uint8_t plugin_count;
};

typedef struct {
    uint32_t frame_left;
    bool     ended;
    bool     failed;
} DlStream;

typedef enum { WlOk, WlError, WlTimeout } WaitResult;

static bool emit(TagTinkerWifi* w, const TtWifiEvent* ev) {
    return w->cb ? w->cb(ev, w->user) : false;
}

static void emit_text(TagTinkerWifi* w, TtWifiEventType type, const char* text) {
    TtWifiEvent ev = {.type = type, .text = text};
    emit(w, &ev);
}

static void emit_progress(TagTinkerWifi* w, uint8_t percent, const char* text) {
    TtWifiEvent ev = {.type = TtWifiEvtProgress, .percent = percent, .text = text};
    emit(w, &ev);
}

static bool stopping(const TagTinkerWifi* w) {
    return w->cancel || !w->running;
}

static WaitResult wait_for_line(
    TagTinkerWifi* w,
    const char* tag,
    char* out_rest,
    size_t out_rest_size,
    uint32_t timeout_ms) {
    size_t tag_len = strlen(tag);
    uint32_t start = furi_get_tick();
    while((furi_get_tick() - start) < timeout_ms) {
        if(!w->running) break;
        if(!esp_at_receive(w->esp_at, &w->msg, 200)) continue;
        const char* rest = NULL;
        WaitResult result = WlOk;
        if(strncmp(w->msg.line, tag, tag_len) == 0) {
            rest = w->msg.line + tag_len;
        } else if(strncmp(w->msg.line, "[ERROR]", 7) == 0) {
            rest = w->msg.line + 7;
            while(*rest == ' ') rest++;
            result = WlError;
        }
        if(!rest) continue;
        if(out_rest && out_rest_size) {
            strncpy(out_rest, rest, out_rest_size - 1);
            out_rest[out_rest_size - 1] = 0;
        }
        return result;
    }
    return WlTimeout;
}

static void drop_old_lines(TagTinkerWifi* w) {
    for(uint8_t i = 0; i < 16; i++) {
        if(!esp_at_receive(w->esp_at, &w->msg, 0)) break;
    }
}

static bool j_find_key(const char* json, const char* key, size_t* out_pos) {
    char pat[40];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char* p = strstr(json, pat);
    if(!p) return false;
    *out_pos = (size_t)(p - json);
    return true;
}

static bool j_get_string(const char* json, const char* key, char* out, size_t cap) {
    size_t pos;
    if(!j_find_key(json, key, &pos)) return false;
    const char* p = strchr(json + pos, ':');
    if(!p) return false;
    p++;
    while(*p == ' ' || *p == '\t') p++;
    if(*p != '"') return false;
    p++;
    size_t i = 0;
    while(*p && *p != '"' && i + 1 < cap) {
        if(*p == '\\' && p[1]) p++;
        out[i++] = *p++;
    }
    out[i] = 0;
    return true;
}

static bool j_get_int(const char* json, const char* key, int32_t* out) {
    size_t pos;
    if(!j_find_key(json, key, &pos)) return false;
    const char* p = strchr(json + pos, ':');
    if(!p) return false;
    p++;
    while(*p == ' ' || *p == '\t') p++;
    *out = (int32_t)strtol(p, NULL, 10);
    return true;
}

static const char* j_array_start(const char* json, const char* key) {
    size_t pos;
    if(!j_find_key(json, key, &pos)) return NULL;
    const char* p = strchr(json + pos, '[');
    return p ? p + 1 : NULL;
}

static bool j_next_element(const char** cursor, const char** out_start, size_t* out_len) {
    const char* p = *cursor;
    while(*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r' || *p == ',') p++;
    if(*p == ']' || *p == '\0') {
        *cursor = p;
        return false;
    }

    const char* start = p;
    if(*p == '{') {
        int depth = 0;
        bool in_str = false;
        while(*p) {
            if(in_str) {
                if(*p == '\\' && p[1]) {
                    p++;
                } else if(*p == '"') {
                    in_str = false;
                }
            } else if(*p == '"') {
                in_str = true;
            } else if(*p == '{') {
                depth++;
            } else if(*p == '}') {
                depth--;
                if(depth == 0) {
                    p++;
                    break;
                }
            }
            p++;
        }
    } else if(*p == '"') {
        p++;
        while(*p && *p != '"') {
            if(*p == '\\' && p[1]) p++;
            p++;
        }
        if(*p == '"') p++;
    } else {
        while(*p && *p != ',' && *p != ']') p++;
    }
    *out_start = start;
    *out_len = (size_t)(p - start);
    *cursor = p;
    return true;
}

static void j_copy_unquoted(const char* start, size_t len, char* out, size_t cap) {
    size_t s = 0, e = len;
    if(len >= 2 && start[0] == '"' && start[len - 1] == '"') {
        s = 1;
        e = len - 1;
    }
    size_t i = 0;
    for(size_t k = s; k < e && i + 1 < cap; k++) {
        if(start[k] == '\\' && k + 1 < e) k++;
        out[i++] = start[k];
    }
    out[i] = 0;
}

static void url_encode(char* dst, size_t dst_cap, const char* src) {
    static const char hex[] = "0123456789ABCDEF";
    size_t i = 0;
    for(const unsigned char* p = (const unsigned char*)src; *p && i + 4 < dst_cap; p++) {
        unsigned char c = *p;
        bool safe = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
                    c == '-' || c == '_' || c == '.' || c == '~';
        if(safe) {
            dst[i++] = (char)c;
        } else {
            dst[i++] = '%';
            dst[i++] = hex[c >> 4];
            dst[i++] = hex[c & 0xF];
        }
    }
    dst[i] = 0;
}

static size_t parse_begin(char* json, size_t len, char* saved) {
    *saved = json[len];
    json[len] = 0;
    return len;
}

static void parse_param(const char* json, TtWifiParam* pp) {
    j_get_string(json, "key", pp->key, sizeof(pp->key));
    j_get_string(json, "label", pp->label, sizeof(pp->label));
    if(!pp->label[0]) strncpy(pp->label, pp->key, sizeof(pp->label) - 1);
    j_get_string(json, "default", pp->default_value, sizeof(pp->default_value));

    char type_str[16] = "string";
    j_get_string(json, "type", type_str, sizeof(type_str));
    if(strcmp(type_str, "int") == 0) {
        pp->type = TT_PARAM_INT;
        pp->int_max = 100;
        j_get_int(json, "min", &pp->int_min);
        j_get_int(json, "max", &pp->int_max);
    } else if(strcmp(type_str, "bool") == 0) {
        pp->type = TT_PARAM_BOOL;
    } else if(strcmp(type_str, "enum") == 0) {
        pp->type = TT_PARAM_ENUM;
        const char* cur = j_array_start(json, "options");
        const char* start;
        size_t len;
        while(cur && pp->option_count < TT_WIFI_MAX_OPTIONS && j_next_element(&cur, &start, &len)) {
            j_copy_unquoted(
                start, len, pp->options[pp->option_count], sizeof(pp->options[0]));
            pp->option_count++;
        }
        if(pp->option_count == 0) pp->type = TT_PARAM_STRING;
    } else {
        pp->type = TT_PARAM_STRING;
    }
}

bool tagtinker_wifi_plugin_load(TagTinkerWifi* w, uint8_t index, TagTinkerWifiPlugin* out) {
    memset(out, 0, sizeof(*out));
    if(index >= w->plugin_count || !w->body) return false;

    char* json = w->body + w->plugins[index].start;
    char saved;
    size_t len = parse_begin(json, w->plugins[index].len, &saved);

    j_get_string(json, "id", out->id, sizeof(out->id));
    strncpy(out->name, w->plugins[index].name, sizeof(out->name) - 1);

    const char* cur = j_array_start(json, "params");
    const char* start;
    size_t elen;
    while(cur && out->param_count < TT_WIFI_MAX_PARAMS && j_next_element(&cur, &start, &elen)) {
        char* pj = json + (start - json);
        char psaved;
        size_t plen = parse_begin(pj, elen, &psaved);
        parse_param(pj, &out->params[out->param_count]);
        pj[plen] = psaved;
        out->param_count++;
    }

    json[len] = saved;
    return out->id[0] != 0;
}

uint8_t tagtinker_wifi_plugin_count(const TagTinkerWifi* w) {
    return w->plugin_count;
}

const char* tagtinker_wifi_plugin_name(const TagTinkerWifi* w, uint8_t index) {
    return index < w->plugin_count ? w->plugins[index].name : "";
}

static void explain_error(const char* text, char* err, size_t err_size) {
    const char* code_text = strstr(text, "code=");
    if(!code_text) {
        snprintf(err, err_size, "%s", text);
        return;
    }
    int code = atoi(code_text + 5);
    if(code >= 500) {
        snprintf(err, err_size, "The plugin server failed.\nTry another or try later.");
    } else if(code > 0) {
        snprintf(err, err_size, "The plugin server refused\n(code %d).", code);
    } else {
        snprintf(err, err_size, "Could not reach\nthe plugin server.");
    }
}

static WaitResult dl_start(TagTinkerWifi* w, const char* url, uint32_t* out_size, char* err, size_t err_size) {
    char cmd[480];
    snprintf(cmd, sizeof(cmd), "[DOWNLOAD/START]{\"url\":\"%s\"}", url);
    drop_old_lines(w);
    esp_at_send(w->esp_at, cmd);

    char rest[80] = {0};
    WaitResult r = wait_for_line(w, "[DOWNLOAD/START/SUCCESS]", rest, sizeof(rest), DL_START_WAIT_MS);
    if(r == WlOk) {
        int32_t size = 0;
        j_get_int(rest, "size", &size);
        *out_size = size > 0 ? (uint32_t)size : 0;
    } else if(r == WlError) {
        explain_error(rest, err, err_size);
    } else {
        snprintf(err, err_size, "The plugin server\ndid not answer.");
    }
    return r;
}

static bool dl_stream_begin(TagTinkerWifi* w, DlStream* s) {
    memset(s, 0, sizeof(*s));
    esp_at_arm_raw(w->esp_at, "[DOWNLOAD/STREAM/BEGIN]");
    esp_at_send(w->esp_at, "[DOWNLOAD/STREAM]");
    if(wait_for_line(w, "[DOWNLOAD/STREAM/BEGIN]", NULL, 0, DL_START_WAIT_MS) == WlOk) return true;
    esp_at_end_raw(w->esp_at);
    return false;
}

static size_t dl_read_exact(TagTinkerWifi* w, uint8_t* out, size_t len) {
    size_t got = 0;
    uint32_t last = furi_get_tick();
    while(got < len && !stopping(w)) {
        size_t n = esp_at_read_raw(w->esp_at, out + got, len - got, DL_POLL_MS);
        if(n) {
            got += n;
            last = furi_get_tick();
        } else if((furi_get_tick() - last) >= DL_CHUNK_TIMEOUT_MS) {
            break;
        }
    }
    return got;
}

static size_t dl_stream_read(TagTinkerWifi* w, DlStream* s, uint8_t* out, size_t len) {
    size_t got = 0;
    while(got < len && !s->ended && !s->failed) {
        if(s->frame_left == 0) {
            uint8_t head[4];
            if(dl_read_exact(w, head, sizeof(head)) < sizeof(head)) {
                s->failed = true;
                break;
            }
            uint32_t frame = (uint32_t)head[0] | ((uint32_t)head[1] << 8) |
                             ((uint32_t)head[2] << 16) | ((uint32_t)head[3] << 24);
            if(frame == 0) {
                s->ended = true;
                break;
            }
            if(frame > 65536) {
                s->failed = true;
                break;
            }
            s->frame_left = frame;
        }
        size_t want = len - got;
        if(want > s->frame_left) want = s->frame_left;
        size_t n = dl_read_exact(w, out + got, want);
        got += n;
        s->frame_left -= n;
        if(n < want) s->failed = true;
    }
    return got;
}

static bool dl_stream_finish(TagTinkerWifi* w, DlStream* s) {
    while(!s->ended && !s->failed) {
        dl_stream_read(w, s, w->chunk, sizeof(w->chunk));
    }
    if(!s->ended) esp_at_send(w->esp_at, "[DOWNLOAD/CANCEL]");
    esp_at_end_raw(w->esp_at);
    if(!s->ended) {
        wait_for_line(w, "[DOWNLOAD/CANCEL/SUCCESS]", NULL, 0, DL_END_WAIT_MS);
        return false;
    }
    return wait_for_line(w, "[DOWNLOAD/STREAM/END]", NULL, 0, DL_END_WAIT_MS) == WlOk;
}

static void handle_check(TagTinkerWifi* w) {
    char rest[8] = {0};
    for(uint8_t i = 0; i < STATUS_TRIES && w->running; i++) {
        drop_old_lines(w);
        esp_at_send(w->esp_at, "[WIFI/STATUS]");
        if(wait_for_line(w, "[WIFI/STATUS/SUCCESS]", rest, sizeof(rest), STATUS_WAIT_MS) == WlOk) {
            emit_text(w, strncmp(rest, "true", 4) == 0 ? TtWifiEvtOnline : TtWifiEvtOffline, NULL);
            return;
        }
    }
    emit_text(w, TtWifiEvtNoBoard, NULL);
}

static bool index_plugins(TagTinkerWifi* w) {
    const char* cur = j_array_start(w->body, "plugins");
    const char* start;
    size_t len;
    uint8_t count = 0;
    while(cur && count < TT_WIFI_MAX_PLUGINS && j_next_element(&cur, &start, &len)) {
        PluginEntry* e = &w->plugins[count];
        e->start = (size_t)(start - w->body);
        e->len = len;
        e->name[0] = 0;
        char* json = w->body + e->start;
        char saved;
        parse_begin(json, len, &saved);
        if(!j_get_string(json, "name", e->name, sizeof(e->name)))
            j_get_string(json, "id", e->name, sizeof(e->name));
        json[len] = saved;
        if(e->name[0]) count++;
    }
    w->plugin_count = count;
    return count > 0;
}

static void handle_list_plugins(TagTinkerWifi* w) {
    w->plugin_count = 0;
    free(w->body);
    w->body = NULL;

    char err[80] = {0};
    uint32_t size = 0;
    if(dl_start(w, TT_CLOUD_BASE_URL "/plugins", &size, err, sizeof(err)) != WlOk) {
        emit_text(w, TtWifiEvtListFailed, err);
        return;
    }
    if(size == 0) size = PLUGIN_BODY_UNKNOWN;
    if(size > PLUGIN_BODY_MAX) {
        emit_text(w, TtWifiEvtListFailed, "The plugin list is too big");
        return;
    }
    if(memmgr_heap_get_max_free_block() < size + HEAP_RESERVE) {
        emit_text(w, TtWifiEvtListFailed, "Not enough memory");
        return;
    }

    DlStream s;
    if(!dl_stream_begin(w, &s)) {
        emit_text(w, TtWifiEvtListFailed, "The download did not start");
        return;
    }
    w->body = malloc(size + 1);
    size_t got = dl_stream_read(w, &s, (uint8_t*)w->body, size);
    w->body[got] = 0;
    if(!dl_stream_finish(w, &s) || !index_plugins(w)) {
        emit_text(w, TtWifiEvtListFailed, "The plugin list did not arrive");
        return;
    }
    emit_text(w, TtWifiEvtPlugins, NULL);
}

static const char* receive_image(TagTinkerWifi* w, DlStream* s) {
    uint8_t hdr[8];
    if(dl_stream_read(w, s, hdr, sizeof(hdr)) < sizeof(hdr)) return "The image did not arrive";

    TtWifiEvent begin = {
        .type = TtWifiEvtResultBegin,
        .width = (uint16_t)(hdr[0] | (hdr[1] << 8)),
        .height = (uint16_t)(hdr[2] | (hdr[3] << 8)),
        .planes = hdr[4],
    };
    uint32_t stride = ((begin.width + 31U) / 32U) * 4U;
    if(begin.width == 0 || begin.width > 1024 || begin.height == 0 || begin.height > 1024 ||
       begin.planes < 1 || begin.planes > 2 || stride != (uint32_t)(hdr[6] | (hdr[7] << 8))) {
        return "The image is not valid";
    }
    if(!emit(w, &begin)) return "Could not save to the SD card";

    uint32_t total = stride * begin.height * begin.planes;
    uint32_t received = 0;
    uint8_t last_pct = 50;
    while(received < total) {
        size_t want = total - received;
        if(want > sizeof(w->chunk)) want = sizeof(w->chunk);
        size_t got = dl_stream_read(w, s, w->chunk, want);
        if(got < want) return "The image did not arrive";
        TtWifiEvent ev = {.type = TtWifiEvtResultChunk, .data = w->chunk, .data_len = (uint16_t)got};
        if(!emit(w, &ev)) return "Could not save to the SD card";
        received += (uint32_t)got;

        uint8_t pct = (uint8_t)(50 + (received * 45) / total);
        if(pct >= last_pct + 10) {
            emit_progress(w, pct, "Receiving image");
            last_pct = pct;
        }
    }
    return NULL;
}

static void run_failed(TagTinkerWifi* w, const char* text) {
    if(!stopping(w)) emit_text(w, TtWifiEvtRunFailed, text);
}

static void handle_run_plugin(TagTinkerWifi* w, const WifiCmd* cmd) {
    emit_progress(w, 15, "Asking the server");

    const char* accent_str =
        cmd->accent == TT_ACCENT_RED ? "red" : (cmd->accent == TT_ACCENT_YELLOW ? "yellow" : "none");

    char url[420];
    int off = snprintf(
        url, sizeof(url), "%s/render/%s?w=%u&h=%u&accent=%s", TT_CLOUD_BASE_URL,
        cmd->id, cmd->target_w, cmd->target_h, accent_str);
    for(uint8_t i = 0; i < cmd->n_params && off > 0 && (size_t)off < sizeof(url) - 4; i++) {
        char enc[192];
        url_encode(enc, sizeof(enc), cmd->vals[i]);
        off += snprintf(url + off, sizeof(url) - (size_t)off, "&%s=%s", cmd->keys[i], enc);
    }
    if(off < 0 || (size_t)off >= sizeof(url)) {
        run_failed(w, "The settings are too long");
        return;
    }

    char err[80] = {0};
    uint32_t size = 0;
    if(dl_start(w, url, &size, err, sizeof(err)) != WlOk) {
        run_failed(w, err);
        return;
    }
    if(stopping(w)) {
        esp_at_send(w->esp_at, "[DOWNLOAD/CANCEL]");
        wait_for_line(w, "[DOWNLOAD/CANCEL/SUCCESS]", NULL, 0, DL_END_WAIT_MS);
        return;
    }

    emit_progress(w, 50, "Receiving image");

    DlStream s;
    if(!dl_stream_begin(w, &s)) {
        run_failed(w, "The download did not start");
        return;
    }
    const char* problem = receive_image(w, &s);
    if(problem) s.failed = true;
    if(!dl_stream_finish(w, &s) && !problem) problem = "The image did not arrive";
    if(!problem) {
        TtWifiEvent end = {.type = TtWifiEvtResultEnd};
        if(emit(w, &end)) return;
        problem = "Could not save to the SD card";
    }
    emit_text(w, TtWifiEvtResultAbort, NULL);
    run_failed(w, problem);
}

static int32_t worker_thread(void* ctx) {
    TagTinkerWifi* w = ctx;
    while(w->running) {
        if(furi_message_queue_get(w->cmd_queue, &w->cmd, 200) != FuriStatusOk) continue;
        w->cancel = false;
        switch(w->cmd.type) {
        case WcCheck:
            handle_check(w);
            break;
        case WcListPlugins:
            handle_list_plugins(w);
            break;
        case WcRunPlugin:
            handle_run_plugin(w, &w->cmd);
            break;
        }
    }
    return 0;
}

static void enqueue(TagTinkerWifi* w, WifiCmdType type) {
    WifiCmd cmd = {.type = type};
    furi_message_queue_put(w->cmd_queue, &cmd, 100);
}

void tagtinker_wifi_check(TagTinkerWifi* w) {
    enqueue(w, WcCheck);
}

void tagtinker_wifi_list_plugins(TagTinkerWifi* w) {
    enqueue(w, WcListPlugins);
}

void tagtinker_wifi_cancel(TagTinkerWifi* w) {
    w->cancel = true;
}

void tagtinker_wifi_run_plugin(
    TagTinkerWifi* w,
    const char* id,
    uint16_t target_w,
    uint16_t target_h,
    uint8_t accent,
    const TtWifiKV* params,
    uint8_t n_params) {
    WifiCmd cmd = {
        .type = WcRunPlugin,
        .target_w = target_w,
        .target_h = target_h,
        .accent = accent,
    };
    strncpy(cmd.id, id, sizeof(cmd.id) - 1);
    if(n_params > TT_WIFI_MAX_PARAMS) n_params = TT_WIFI_MAX_PARAMS;
    cmd.n_params = n_params;
    for(uint8_t i = 0; i < n_params; i++) {
        strncpy(cmd.keys[i], params[i].key, sizeof(cmd.keys[i]) - 1);
        strncpy(cmd.vals[i], params[i].value, sizeof(cmd.vals[i]) - 1);
    }
    furi_message_queue_put(w->cmd_queue, &cmd, 100);
}

bool tagtinker_wifi_has_memory(void) {
    return memmgr_get_free_heap() >= HEAP_MIN_FREE &&
           memmgr_heap_get_max_free_block() >= HEAP_MIN_BLOCK;
}

TagTinkerWifi* tagtinker_wifi_alloc(TtWifiEventCb cb, void* user) {
    GpioRemapSettings gpio_remap;
    gpio_remap_settings_load(&gpio_remap);
    FuriHalSerialId serial_id = (gpio_remap.esp32_uart_channel == GpioRemapEsp32UartLpuart)
                                     ? FuriHalSerialIdLpuart
                                     : FuriHalSerialIdUsart;
    EspAt* esp_at = esp_at_alloc(serial_id, ESP_BAUD);
    if(!esp_at) return NULL;

    TagTinkerWifi* w = malloc(sizeof(*w));
    memset(w, 0, sizeof(*w));
    w->esp_at = esp_at;
    w->cb = cb;
    w->user = user;
    w->cmd_queue = furi_message_queue_alloc(2, sizeof(WifiCmd));
    w->running = true;
    w->worker = furi_thread_alloc_ex("TtWifiCmd", 4096, worker_thread, w);
    furi_thread_start(w->worker);
    return w;
}

void tagtinker_wifi_free(TagTinkerWifi* w) {
    if(!w) return;
    w->running = false;
    furi_thread_join(w->worker);
    furi_thread_free(w->worker);
    esp_at_free(w->esp_at);
    furi_message_queue_free(w->cmd_queue);
    free(w->body);
    free(w);
}
