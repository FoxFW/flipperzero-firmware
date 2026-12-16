#include <furi.h>
#include <furi_hal.h>
#include <gui/gui.h>
#include <gui/view_port.h>
#include <gui/view_holder.h>
#include <gui/modules/text_input.h>
#include <gui/elements.h>
#include <gui/icon.h>
#include <input/input.h>
#include <storage/storage.h>
#include <notification/notification.h>
#include <notification/notification_messages.h>
#include <loader/loader.h>
#include <dialogs/dialogs.h>
#include <subghz/devices/devices.h>
#include <lib/subghz/devices/cc1101_int/cc1101_int_interconnect.h>
#include "helpers/radio_device_loader.h"
#include <lib/subghz/subghz_worker.h>
#include <lib/subghz/subghz_file_encoder_worker.h>
#include <lib/subghz/transmitter.h>
#include <lib/flipper_format/flipper_format.h>
#include <lib/toolbox/level_duration.h>
#include <lib/subghz/environment.h>
#include <lib/subghz/protocols/raw.h>
#include <lib/subghz/receiver.h>
#include <lib/subghz/protocols/base.h>
#include <lib/subghz/types.h>
#include <lib/subghz/protocols/protocol_items.h>
#include <lib/toolbox/stream/stream.h>
#include <lib/toolbox/stream/file_stream.h>
#include <lib/toolbox/strint.h>
#include <fox_subghz_rollback_icons.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#define TAG "FoxRollback"

#define RB_REC_NAME  "fox_rb_rec"
#define RB_REC_PATH  EXT_PATH("subghz/fox_rb_rec.sub")
#define RB_SEQ_PATH  EXT_PATH("apps_data/subghz/fox_rb_seq.sub")
#define RB_ACCUM_PATH EXT_PATH("apps_data/subghz/fox_rb_acc.sub")
#define RB_EDIT_PATH  EXT_PATH("apps_data/subghz/fox_rb_edit.sub")
#define RB_SAVE_DIR  EXT_PATH("subghz")

#define RB_DETECT_MS     2000u
#define RB_WAIT_MS       8000u
#define RB_RSSI_MARGIN   6.0f
#define RB_DETECT_MARGIN 15.0f
#define RB_GATE_HOLD_MS  400u
#define RB_COUNT_MARGIN  15.0f
#define RB_REC_MAX_MS    300000u
#define RB_PRESS_GAP_US  150000
#define RB_RAW_CLAMP_US  500000
#define RB_JOIN_GAP_US  1500000
#define RB_MIN_EDGES     8
#define RB_MAX_EDGES     4096

#define RB_MAX_PRESSES 5
#define RB_MIN_PRESSES 2
#define RB_PROTO_SZ    24
#define RB_STR_SZ      96

typedef struct {
    const char*         name;
    FuriHalSubGhzPreset preset;
    bool                is_am;
} RbMod;
static const RbMod RB_MODS[] = {
    {"AM650", FuriHalSubGhzPresetOok650Async, true},
    {"AM270", FuriHalSubGhzPresetOok270Async, true},
    {"FM238", FuriHalSubGhzPreset2FSKDev238Async, false},
    {"FM476", FuriHalSubGhzPreset2FSKDev476Async, false},
};
#define RB_MOD_COUNT ((int)(sizeof(RB_MODS) / sizeof(RB_MODS[0])))

typedef struct {
    uint32_t    freq;
    const char* name;
} RbFreq;
static const RbFreq RB_FREQS[] = {
    {433920000u, "433.92"},
    {434420000u, "434.42"},
    {315000000u, "315.00"},
    {868350000u, "868.35"},
    {313000000u, "313.00"},
    {390000000u, "390.00"},
};
#define RB_FREQ_COUNT ((int)(sizeof(RB_FREQS) / sizeof(RB_FREQS[0])))

typedef enum {
    RbScreenStart,
    RbScreenManual,
    RbScreenDetect,
    RbScreenRecord,
    RbScreenFinal,
    RbScreenSending,
    RbScreenSaved,
    RbScreenError,
    RbScreenLoading,
    RbScreenEdit,
} RbScreen;

typedef enum {
    RbModeRollback,
    RbModeReplay,
} RbMode;

typedef enum {
    RbDetectScanning,
    RbDetectFound,
    RbDetectFailed,
} RbDetectState;

typedef enum {
    RbMergeOk,
    RbMergeFreq,
    RbMergeNotRaw,
    RbMergeNone,
    RbMergeFull,
    RbMergeErr,
} RbMergeRc;

typedef struct {
    bool decoded;
    bool unlock;
} RbPressInfo;

typedef struct {
    Gui*              gui;
    ViewPort*         view_port;
    FuriMessageQueue* input_queue;
    FuriMutex*        mutex;
    NotificationApp*  notifications;
    FuriThread*       worker;

    RbScreen screen;
    RbMode   mode;
    RbDetectState detect_state;
    bool     detect_accept;
    bool     exit_requested;
    bool     finish_requested;
    bool     cancel_requested;
    bool     open_in_subghz;
    bool     dev_inited;
    bool     preset_locked;

    int      count;
    int      captured;
    int      total_bursts;
    uint32_t discard_mask;
    int      recommended;
    int      error_rc;
    int      final_sel;
    int      start_sel;
    int      man_sel;
    int      man_freq;
    int      man_mod;
    bool     saved;
    bool     decoded;

    uint32_t locked_freq;
    int      locked_mod;
    float    noise_floor;
    char     freq_name[12];
    char     proto[RB_PROTO_SZ];
    char     serial[20];
    char     save_base[64];
    TextInput* text_input;
    ViewHolder* view_holder;
    char     kb_buf[64];
    volatile bool kb_commit;
    volatile bool kb_cancel;
    bool     kb_active;
    RbPressInfo presses[RB_MAX_PRESSES];
    int      accum_count;
    int      ref_te;
    int      ref_mean;
    bool     ref_set;
    int      sig_rejects;
    volatile bool merge_requested;
    uint8_t  edit_order[RB_MAX_PRESSES];
    int      edit_count;
    int      edit_sel;
    bool     edit_grab;
    uint32_t edit_hash[RB_MAX_PRESSES];
    uint32_t anim;
} RbApp;

typedef struct {
    void*           raw;
    SubGhzReceiver* receiver;
    RbApp*          app;
    bool            activity;
    int             edges;
    bool            got_meta;
    bool            burst_counted;
    volatile bool   decode_gate;
    volatile bool   count_gate;
    bool            gate_prev;
} RbRecFeed;

static const char* rb_preset_name(FuriHalSubGhzPreset p) {
    switch(p) {
    case FuriHalSubGhzPresetOok650Async: return "FuriHalSubGhzPresetOok650Async";
    case FuriHalSubGhzPresetOok270Async: return "FuriHalSubGhzPresetOok270Async";
    case FuriHalSubGhzPreset2FSKDev238Async: return "FuriHalSubGhzPreset2FSKDev238Async";
    case FuriHalSubGhzPreset2FSKDev476Async: return "FuriHalSubGhzPreset2FSKDev476Async";
    default: return "FuriHalSubGhzPresetOok650Async";
    }
}

static void rb_set_screen(RbApp* app, RbScreen screen) {
    furi_mutex_acquire(app->mutex, FuriWaitForever);
    app->screen = screen;
    furi_mutex_release(app->mutex);
}

static void rb_clear_accum(RbApp* app) {
    app->accum_count = 0;
    app->ref_set = false;
    app->sig_rejects = 0;
    Storage* st = furi_record_open(RECORD_STORAGE);
    storage_simply_remove(st, RB_ACCUM_PATH);
    furi_record_close(RECORD_STORAGE);
}

static void rb_parse_serial(const char* text, char* out, size_t out_sz) {
    out[0] = '\0';
    if(!text) return;
    const char* s = strstr(text, "Sn:");
    if(!s) s = strstr(text, "Ser:");
    if(!s) s = strstr(text, "Serial:");
    if(!s) return;
    s = strchr(s, ':');
    if(!s) return;
    s++;
    while(*s == ' ') s++;
    size_t i = 0;
    while(*s && *s != ' ' && *s != '\n' && i < out_sz - 1) out[i++] = *s++;
    out[i] = '\0';
}

static void rb_rec_rx_cb(
    SubGhzReceiver* receiver, SubGhzProtocolDecoderBase* decoder_base, void* ctx) {
    RbRecFeed* fd = ctx;
    RbApp* app = fd->app;
    if(decoder_base && decoder_base->protocol && decoder_base->protocol->name) {
        FuriString* s = furi_string_alloc();
        char text[RB_STR_SZ];
        text[0] = '\0';
        if(subghz_protocol_decoder_base_get_string(decoder_base, s)) {
            strncpy(text, furi_string_get_cstr(s), RB_STR_SZ - 1);
            text[RB_STR_SZ - 1] = '\0';
        }
        furi_string_free(s);
        bool is_unlock = (strstr(text, "nlock") || strstr(text, "UNLOCK") || strstr(text, "Unlk"));
        furi_mutex_acquire(app->mutex, FuriWaitForever);
        int idx = app->count - 1;
        if(idx >= 0 && idx < RB_MAX_PRESSES) {
            app->presses[idx].decoded = true;
            app->presses[idx].unlock = is_unlock;
        }
        if(!fd->got_meta) {
            strncpy(app->proto, decoder_base->protocol->name, RB_PROTO_SZ - 1);
            app->proto[RB_PROTO_SZ - 1] = '\0';
            rb_parse_serial(text, app->serial, sizeof(app->serial));
            app->recommended =
                (strstr(app->proto, "Honda") || strstr(app->proto, "HONDA")) ? 5 :
                (strstr(app->proto, "KeeLoq") || strstr(app->proto, "KL"))   ? 2 : 3;
            app->decoded = true;
            app->mode = (decoder_base->protocol->type == SubGhzProtocolTypeDynamic) ?
                            RbModeRollback :
                            RbModeReplay;
            fd->got_meta = true;
        }
        furi_mutex_release(app->mutex);
    }
    subghz_receiver_reset(receiver);
}

static void rb_rec_feed_cb(void* ctx, bool level, uint32_t duration) {
    RbRecFeed* fd = ctx;
    uint32_t rawdur = (duration > (uint32_t)RB_RAW_CLAMP_US) ? (uint32_t)RB_RAW_CLAMP_US : duration;
    subghz_protocol_decoder_raw_feed(fd->raw, level, rawdur);
    if(fd->decode_gate) {
        if(!fd->gate_prev) subghz_receiver_reset(fd->receiver);
        subghz_receiver_decode(fd->receiver, level, duration);
    }
    fd->gate_prev = fd->decode_gate;

    if(duration >= (uint32_t)RB_PRESS_GAP_US) {
        fd->activity = false;
        fd->edges = 0;
        fd->burst_counted = false;
    } else {
        fd->activity = true;
        fd->edges++;
        if(!fd->burst_counted && fd->edges >= RB_MIN_EDGES && fd->count_gate) {
            RbApp* app = fd->app;
            bool counted = false;
            furi_mutex_acquire(app->mutex, FuriWaitForever);
            if(app->count < RB_MAX_PRESSES && app->total_bursts < 32) {
                app->total_bursts++;
                app->count =
                    app->accum_count + app->total_bursts - __builtin_popcount(app->discard_mask);
                counted = true;
            }
            furi_mutex_release(app->mutex);
            fd->burst_counted = true;
            if(counted) notification_message(app->notifications, &sequence_single_vibro);
        }
    }
}

static void rb_rec_overrun_cb(void* ctx) {
    RbRecFeed* fd = ctx;
    subghz_protocol_decoder_raw_reset(fd->raw);
    subghz_receiver_reset(fd->receiver);
}

static bool rb_record(RbApp* app, const SubGhzDevice* device, uint32_t freq, int mod) {
    SubGhzEnvironment* env = subghz_environment_alloc();
    void* raw = subghz_protocol_decoder_raw_alloc(env);
    subghz_environment_set_protocol_registry(env, &subghz_protocol_registry);
    SubGhzReceiver* receiver = subghz_receiver_alloc_init(env);
    subghz_receiver_set_filter(receiver, SubGhzProtocolFlag_Decodable);

    RbRecFeed feed = {.raw = raw, .receiver = receiver, .app = app, .activity = false, .edges = 0, .got_meta = false, .burst_counted = false, .decode_gate = false, .count_gate = false, .gate_prev = false};
    subghz_receiver_set_rx_callback(receiver, rb_rec_rx_cb, &feed);

    SubGhzWorker* worker = subghz_worker_alloc();
    subghz_worker_set_overrun_callback(worker, (SubGhzWorkerOverrunCallback)rb_rec_overrun_cb);
    subghz_worker_set_pair_callback(worker, (SubGhzWorkerPairCallback)rb_rec_feed_cb);
    subghz_worker_set_context(worker, &feed);

    SubGhzRadioPreset rp;
    rp.name = furi_string_alloc_set(rb_preset_name(RB_MODS[mod].preset));
    rp.frequency = freq;
    rp.data = NULL;
    rp.data_size = 0;

    subghz_devices_reset(device);
    subghz_devices_idle(device);
    subghz_devices_load_preset(device, RB_MODS[mod].preset, NULL);
    subghz_devices_set_frequency(device, freq);

    if(app->preset_locked) {
        subghz_devices_set_rx(device);
        float nf = subghz_devices_get_rssi(device);
        for(int k = 0; k < 6; k++) {
            float r = subghz_devices_get_rssi(device);
            if(r > nf) nf = r;
            furi_delay_ms(5);
        }
        app->noise_floor = nf;
        subghz_devices_idle(device);
    }

    bool ok = subghz_protocol_raw_save_to_file_init((SubGhzProtocolDecoderRAW*)raw, RB_REC_NAME, &rp);
    if(ok) {
        furi_mutex_acquire(app->mutex, FuriWaitForever);
        app->count = app->accum_count;
        app->finish_requested = false;
        furi_mutex_release(app->mutex);

        notification_message(app->notifications, &sequence_blink_start_cyan);
        subghz_devices_start_async_rx(device, subghz_worker_rx_callback, worker);
        subghz_worker_start(worker);

        uint32_t start = furi_get_tick();
        uint32_t maxed_at = 0;
        uint32_t gate_hold = 0;
        uint32_t count_hold = 0;
        while(true) {
            furi_mutex_acquire(app->mutex, FuriWaitForever);
            bool finish = app->finish_requested;
            bool cancel = app->cancel_requested;
            bool merge = app->merge_requested;
            int cnt = app->count;
            RbMode md = app->mode;
            furi_mutex_release(app->mutex);
            uint32_t now = furi_get_tick();
            if(cancel || merge) break;
            float rssi = subghz_devices_get_rssi(device);
            if((rssi - app->noise_floor) > RB_RSSI_MARGIN) {
                gate_hold = now;
            }
            if((rssi - app->noise_floor) > RB_COUNT_MARGIN) {
                count_hold = now;
            }
            feed.decode_gate = (now - gate_hold) < furi_ms_to_ticks(RB_GATE_HOLD_MS);
            feed.count_gate = (now - count_hold) < furi_ms_to_ticks(RB_GATE_HOLD_MS);
            if(md == RbModeReplay && cnt >= 1) break;
            if(cnt >= RB_MAX_PRESSES) {
                if(maxed_at == 0) {
                    maxed_at = now;
                } else if((now - maxed_at) > furi_ms_to_ticks(700)) {
                    break;
                }
            }
            if(finish && cnt >= RB_MIN_PRESSES) break;
            if((now - start) > furi_ms_to_ticks(RB_REC_MAX_MS)) break;
            furi_delay_ms(20);
        }

        subghz_worker_stop(worker);
        subghz_devices_stop_async_rx(device);
        subghz_protocol_raw_save_to_file_stop((SubGhzProtocolDecoderRAW*)raw);
        notification_message(app->notifications, &sequence_blink_stop);
    }

    furi_string_free(rp.name);
    subghz_worker_free(worker);
    subghz_receiver_free(receiver);
    subghz_protocol_decoder_raw_free(raw);
    subghz_environment_free(env);
    return ok;
}

static void rb_burst_sig(const int32_t* burst, int bc, int* te_out, int* mean_out) {
    int hist[20];
    for(int i = 0; i < 20; i++) hist[i] = 0;
    long sum = 0;
    int nreal = 0;
    for(int i = 0; i < bc; i++) {
        int a = burst[i] < 0 ? -burst[i] : burst[i];
        if(a >= 100 && a < 2000) {
            sum += a;
            nreal++;
            hist[a / 100]++;
        }
    }
    int te = 350, mean = 0;
    if(nreal > 0) {
        int best = 0, mb = 3;
        for(int b = 0; b < 20; b++)
            if(hist[b] > best) {
                best = hist[b];
                mb = b;
            }
        te = mb * 100 + 50;
        mean = (int)(sum / nreal);
    }
    *te_out = te;
    *mean_out = mean;
}

static void rb_emit_burst(
    Stream* out, FuriString* row, int32_t* burst, int bc, int* got, int* found, int skip,
    int want, bool lead_gap, RbApp* sig_app, int sig_mode) {
    if(*found >= skip && *got < want) {
        bool accept = true;
        if(sig_mode != 0 && sig_app) {
            int te = 0, mean = 0;
            rb_burst_sig(burst, bc, &te, &mean);
            if(!sig_app->ref_set) {
                sig_app->ref_te = te;
                sig_app->ref_mean = mean;
                sig_app->ref_set = true;
            } else if(sig_mode == 2) {
                int dt = te > sig_app->ref_te ? te - sig_app->ref_te : sig_app->ref_te - te;
                int dm = mean > sig_app->ref_mean ? mean - sig_app->ref_mean :
                                                    sig_app->ref_mean - mean;
                bool te_ok = (dt * 100) <= (sig_app->ref_te * 35 + 3000);
                bool mean_ok =
                    (sig_app->ref_mean == 0) || ((dm * 100) <= (sig_app->ref_mean * 35));
                accept = te_ok && mean_ok;
            }
        }
        if(accept) {
            if(*got > 0 || lead_gap) furi_string_cat_printf(row, " %d", -RB_JOIN_GAP_US);
            for(int i = 0; i < bc; i++) furi_string_cat_printf(row, " %ld", (long)burst[i]);
            (*got)++;
            if(furi_string_size(row) > 1024) {
                stream_write_string(out, row);
                furi_string_reset(row);
            }
        } else if(sig_app) {
            sig_app->sig_rejects++;
        }
    }
    (*found)++;
}

static int rb_segment_presses(const char* in_path, const char* out_path, int skip, int want, uint32_t discard_mask, uint32_t freq, const char* preset_name, bool append, bool lead_gap, RbApp* sig_app, int sig_mode) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    Stream* in = file_stream_alloc(storage);
    Stream* out = file_stream_alloc(storage);
    FuriString* line = furi_string_alloc();
    FuriString* row = furi_string_alloc();
    int32_t* burst = malloc(sizeof(int32_t) * RB_MAX_EDGES);
    int got = 0;
    int found = 0;
    int bc = 0;
    int bidx = 0;
    bool in_burst = false;
    bool out_open = false;
    int rc = -1;

    do {
        if(!burst) break;
        if(!file_stream_open(in, in_path, FSAM_READ, FSOM_OPEN_EXISTING)) break;
        if(!file_stream_open(
               out, out_path, FSAM_WRITE, append ? FSOM_OPEN_ALWAYS : FSOM_CREATE_ALWAYS))
            break;
        out_open = true;
        if(append) {
            stream_seek(out, 0, StreamOffsetFromEnd);
        } else {
            furi_string_printf(
                row,
                "Filetype: Flipper SubGhz RAW File\nVersion: 1\nFrequency: %lu\nPreset: %s\nProtocol: RAW\n",
                (unsigned long)freq, preset_name);
            stream_write_string(out, row);
        }
        furi_string_set(row, "RAW_Data:");
        stream_write_string(out, row);
        furi_string_reset(row);

        while(stream_read_line(in, line) && got < want) {
            char* rd = strstr(furi_string_get_cstr(line), "RAW_Data:");
            if(!rd) continue;
            char* p = strchr(rd, ' ');
            int32_t d;
            while(p && strint_to_int32(p, &p, &d, 10) == StrintParseNoError && got < want) {
                bool is_press_gap = (d < 0) && (-d >= RB_PRESS_GAP_US);
                if(is_press_gap) {
                    if(in_burst && bc >= RB_MIN_EDGES) {
                        bool discarded = (discard_mask >> bidx) & 1u;
                        bidx++;
                        if(!discarded) {
                            rb_emit_burst(
                                out, row, burst, bc, &got, &found, skip, want, lead_gap, sig_app,
                                sig_mode);
                        }
                    }
                    in_burst = false;
                    bc = 0;
                } else {
                    in_burst = true;
                    if(bc < RB_MAX_EDGES) burst[bc++] = d;
                }
                if(*p == ',') p++;
            }
        }
        if(in_burst && bc >= RB_MIN_EDGES) {
            bool discarded = (discard_mask >> bidx) & 1u;
            bidx++;
            if(!discarded) {
                rb_emit_burst(
                    out, row, burst, bc, &got, &found, skip, want, lead_gap, sig_app, sig_mode);
            }
        }

        if(furi_string_size(row) > 0) stream_write_string(out, row);
        stream_write_cstring(out, "\n");
        rc = (got < 1) ? (append ? 0 : -2) : got;
    } while(0);

    if(burst) free(burst);
    furi_string_free(row);
    furi_string_free(line);
    file_stream_close(in);
    stream_free(in);
    file_stream_close(out);
    stream_free(out);
    if(rc == -2 && out_open && !append) storage_simply_remove(storage, out_path);
    furi_record_close(RECORD_STORAGE);
    return rc;
}

static int rb_build_sequence(RbApp* app, int want_total) {
    uint32_t freq = app->locked_freq;
    const char* preset = rb_preset_name(RB_MODS[app->locked_mod].preset);
    int from_accum = 0;
    if(app->accum_count > 0) {
        int na = want_total > app->accum_count ? app->accum_count : want_total;
        if(na > 0) {
            from_accum = rb_segment_presses(
                RB_ACCUM_PATH, RB_SEQ_PATH, 0, na, 0, freq, preset, false, false, NULL, 0);
            if(from_accum < 0) from_accum = 0;
        }
    }
    int remain = want_total - from_accum;
    int from_live = 0;
    if(remain > 0) {
        bool create = (from_accum == 0);
        from_live = rb_segment_presses(
            RB_REC_PATH, RB_SEQ_PATH, 0, remain, app->discard_mask, freq, preset, !create,
            !create, NULL, 0);
        if(from_live < 0) from_live = 0;
    }
    return from_accum + from_live;
}

static void rb_resegment(RbApp* app) {
    rb_build_sequence(app, app->count);
}

static void rb_detect(RbApp* app, const SubGhzDevice* device) {
    float noise[RB_FREQ_COUNT];
    subghz_devices_reset(device);
    subghz_devices_idle(device);
    subghz_devices_load_preset(device, RB_MODS[0].preset, NULL);
    for(int i = 0; i < RB_FREQ_COUNT; i++) {
        subghz_devices_idle(device);
        subghz_devices_set_frequency(device, RB_FREQS[i].freq);
        subghz_devices_set_rx(device);
        float nf = subghz_devices_get_rssi(device);
        for(int k = 0; k < 3; k++) {
            float r = subghz_devices_get_rssi(device);
            if(r > nf) nf = r;
            furi_delay_ms(5);
        }
        noise[i] = nf;
    }
    subghz_devices_idle(device);

    while(!app->cancel_requested) {
        int fi = -1;
        float best = RB_DETECT_MARGIN;
        for(int i = 0; i < RB_FREQ_COUNT; i++) {
            if(app->cancel_requested) break;
            subghz_devices_idle(device);
            subghz_devices_set_frequency(device, RB_FREQS[i].freq);
            subghz_devices_set_rx(device);
            furi_delay_ms(3);
            float margin = subghz_devices_get_rssi(device) - noise[i];
            if(margin > best) {
                best = margin;
                fi = i;
            }
        }
        if(fi >= 0) {
            furi_mutex_acquire(app->mutex, FuriWaitForever);
            app->locked_freq = RB_FREQS[fi].freq;
            strncpy(app->freq_name, RB_FREQS[fi].name, sizeof(app->freq_name) - 1);
            app->freq_name[sizeof(app->freq_name) - 1] = '\0';
            app->locked_mod = 0;
            app->noise_floor = noise[fi];
            app->detect_state = RbDetectFound;
            furi_mutex_release(app->mutex);
        }
    }
    subghz_devices_idle(device);
}

typedef struct {
    bool done;
} RbTxCtx;

static void rb_tx_end_cb(void* ctx) {
    RbTxCtx* t = ctx;
    t->done = true;
}

static void rb_transmit(RbApp* app) {
    const SubGhzDevice* device = radio_device_loader_set(NULL, SubGhzRadioDeviceTypeExternalCC1101);
    if(!device) return;
    subghz_devices_reset(device);
    subghz_devices_idle(device);
    subghz_devices_load_preset(device, RB_MODS[app->locked_mod].preset, NULL);
    subghz_devices_set_frequency(device, app->locked_freq);

    SubGhzFileEncoderWorker* enc = subghz_file_encoder_worker_alloc();
    RbTxCtx txc = {.done = false};
    subghz_file_encoder_worker_callback_end(enc, rb_tx_end_cb, &txc);

    if(subghz_file_encoder_worker_start(enc, RB_SEQ_PATH, subghz_devices_get_name(device))) {
        furi_delay_ms(63);
        notification_message(app->notifications, &sequence_blink_start_magenta);
        if(subghz_devices_start_async_tx(device, subghz_file_encoder_worker_get_level_duration, enc)) {
            uint32_t start = furi_get_tick();
            while(!txc.done && subghz_file_encoder_worker_is_running(enc) &&
                  (furi_get_tick() - start) < furi_ms_to_ticks(15000)) {
                furi_delay_ms(20);
            }
            subghz_devices_stop_async_tx(device);
        }
        notification_message(app->notifications, &sequence_blink_stop);
        subghz_file_encoder_worker_stop(enc);
    }
    subghz_file_encoder_worker_free(enc);
    subghz_devices_idle(device);
    subghz_devices_sleep(device);
    radio_device_loader_end(device);
    notification_message(app->notifications, &sequence_success);
}

static void rb_build_name(RbApp* app) {
    char cleanproto[RB_PROTO_SZ];
    int j = 0;
    const char* src = app->decoded && app->proto[0] ? app->proto : "SubGHz";
    for(int i = 0; src[i] && j < RB_PROTO_SZ - 1; i++) {
        char ch = src[i];
        if(ch == ' ') ch = '_';
        cleanproto[j++] = ch;
    }
    cleanproto[j] = '\0';

    const char* am = RB_MODS[app->locked_mod].is_am ? "AM" : "FM";
    char freqshort[8];
    int fk = 0;
    for(int i = 0; app->freq_name[i] && app->freq_name[i] != '.' && fk < 7; i++) {
        freqshort[fk++] = app->freq_name[i];
    }
    freqshort[fk] = '\0';

    if(app->mode == RbModeReplay) {
        snprintf(
            app->save_base, sizeof(app->save_base), "%s_%s_%s_Replay", cleanproto, freqshort, am);
    } else {
        snprintf(
            app->save_base, sizeof(app->save_base), "%s_%s_%s_x%d", cleanproto, freqshort, am,
            app->count);
    }
}

static bool rb_save_as(RbApp* app, const char* name) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    char path[160];
    char finalname[80];
    snprintf(path, sizeof(path), "%s/%s.sub", RB_SAVE_DIR, name);
    snprintf(finalname, sizeof(finalname), "%s.sub", name);
    int suffix = 0;
    while(storage_file_exists(storage, path)) {
        suffix++;
        snprintf(path, sizeof(path), "%s/%s(%d).sub", RB_SAVE_DIR, name, suffix);
        snprintf(finalname, sizeof(finalname), "%s(%d).sub", name, suffix);
    }
    FS_Error err = storage_common_copy(storage, RB_SEQ_PATH, path);
    furi_record_close(RECORD_STORAGE);
    if(err == FSE_OK) {
        strncpy(app->save_base, finalname, sizeof(app->save_base) - 1);
        app->save_base[sizeof(app->save_base) - 1] = '\0';
    }
    return err == FSE_OK;
}

static void rb_kb_result_cb(void* ctx) {
    RbApp* app = ctx;
    app->kb_commit = true;
}

static void rb_kb_back_cb(void* ctx) {
    RbApp* app = ctx;
    app->kb_cancel = true;
}

static void rb_show_keyboard(RbApp* app) {
    strncpy(app->kb_buf, app->save_base, sizeof(app->kb_buf) - 1);
    app->kb_buf[sizeof(app->kb_buf) - 1] = '\0';
    char* ext = strstr(app->kb_buf, ".sub");
    if(ext) *ext = '\0';
    gui_remove_view_port(app->gui, app->view_port);
    app->view_holder = view_holder_alloc();
    view_holder_attach_to_gui(app->view_holder, app->gui);
    view_holder_set_back_callback(app->view_holder, rb_kb_back_cb, app);
    text_input_reset(app->text_input);
    text_input_set_header_text(app->text_input, "Name the capture");
    text_input_set_minimum_length(app->text_input, 1);
    text_input_set_result_callback(
        app->text_input, rb_kb_result_cb, app, app->kb_buf, sizeof(app->kb_buf), false);
    view_holder_set_view(app->view_holder, text_input_get_view(app->text_input));
    app->kb_commit = false;
    app->kb_cancel = false;
    app->kb_active = true;
}

static void rb_hide_keyboard(RbApp* app) {
    view_holder_set_view(app->view_holder, NULL);
    view_holder_free(app->view_holder);
    app->view_holder = NULL;
    gui_add_view_port(app->gui, app->view_port, GuiLayerFullscreen);
    app->kb_active = false;
}

#define RB_BTN_H 14

static void rb_draw_ok_button(Canvas* c, int by, const char* label, bool centered_x, int fixed_x) {
    const Icon* okic = &I_ButtonCenter_7x7;
    int iw = icon_get_width(okic), ih = icon_get_height(okic), gap = 3, pad = 7;
    int content = iw + gap + canvas_string_width(c, label);
    int bw = content + pad * 2;
    int bx = centered_x ? (128 - bw) / 2 : fixed_x;
    canvas_set_color(c, ColorBlack);
    canvas_draw_rbox(c, bx, by, bw, RB_BTN_H, 3);
    canvas_set_color(c, ColorWhite);
    int gx = bx + (bw - content) / 2;
    canvas_draw_icon(c, gx, by + (RB_BTN_H - ih) / 2, okic);
    canvas_draw_str_aligned(c, gx + iw + gap, by + RB_BTN_H / 2, AlignLeft, AlignCenter, label);
    canvas_set_color(c, ColorBlack);
}

static void rb_two_btn(Canvas* c, bool focus_left, const char* left, const char* right, int y) {
    int gap = 4;
    int w = (128 - gap * 3) / 2;
    int lx = gap, rx = gap * 2 + w;
    canvas_set_font(c, FontSecondary);
    canvas_set_color(c, ColorBlack);
    if(focus_left)
        canvas_draw_rbox(c, lx, y, w, RB_BTN_H, 3);
    else
        canvas_draw_rframe(c, lx, y, w, RB_BTN_H, 3);
    if(focus_left) canvas_set_color(c, ColorWhite);
    canvas_draw_str_aligned(c, lx + w / 2, y + RB_BTN_H / 2, AlignCenter, AlignCenter, left);
    canvas_set_color(c, ColorBlack);
    if(!focus_left)
        canvas_draw_rbox(c, rx, y, w, RB_BTN_H, 3);
    else
        canvas_draw_rframe(c, rx, y, w, RB_BTN_H, 3);
    if(!focus_left) canvas_set_color(c, ColorWhite);
    canvas_draw_str_aligned(c, rx + w / 2, y + RB_BTN_H / 2, AlignCenter, AlignCenter, right);
    canvas_set_color(c, ColorBlack);
}

static void rb_icon_lock(Canvas* c, int cx, int cy, bool open, Color fg) {
    Color bg = (fg == ColorBlack) ? ColorWhite : ColorBlack;
    int bx = cx - 4, byb = cy - 1;
    canvas_set_color(c, fg);
    canvas_draw_box(c, bx, byb, 8, 6);
    canvas_set_color(c, bg);
    canvas_draw_line(c, cx, byb + 1, cx, byb + 3);
    canvas_set_color(c, fg);
    if(open) {
        canvas_draw_rframe(c, bx, byb - 6, 6, 6, 2);
    } else {
        canvas_draw_rframe(c, bx + 1, byb - 4, 6, 6, 2);
    }
    canvas_set_color(c, ColorBlack);
}

static void rb_draw_pill(
    Canvas* c, RbApp* app, bool arrows, int nboxes, int fill_from, int fill_to) {
    int px = 3, pw = 122, py = 28, ph = 19;
    canvas_set_color(c, ColorBlack);
    canvas_draw_rframe(c, px, py, pw, ph, 4);
    int midy = py + ph / 2;
    int innerL = px + 6, innerR = px + pw - 6;
    if(arrows) {
        int ax = px + 8, dx = px + pw - 9;
        for(int r = 0; r <= 4; r++) {
            canvas_draw_line(c, ax - r, midy - 2 + r, ax + r, midy - 2 + r);
            canvas_draw_line(c, dx - (4 - r), midy - 2 + r, dx + (4 - r), midy - 2 + r);
        }
        innerL = px + 16;
        innerR = px + pw - 16;
    }
    int n = nboxes;
    if(n > RB_MAX_PRESSES) n = RB_MAX_PRESSES;
    if(n < 1) n = 1;
    int bw = 15, bh = 15, gap = 2;
    int total = n * bw + (n - 1) * gap;
    int bx0 = innerL + ((innerR - innerL) - total) / 2;
    int by = midy - bh / 2;
    for(int i = 0; i < n; i++) {
        int bx = bx0 + i * (bw + gap);
        bool filled = (i >= fill_from && i < fill_to);
        canvas_set_color(c, ColorBlack);
        if(filled) {
            canvas_draw_rbox(c, bx, by, bw, bh, 2);
        } else {
            canvas_draw_rframe(c, bx, by, bw, bh, 2);
        }
        int cx = bx + bw / 2, cyc = by + bh / 2;
        bool open = app->presses[i].decoded && app->presses[i].unlock;
        rb_icon_lock(c, cx, cyc, open, filled ? ColorWhite : ColorBlack);
    }
}

static void rb_arrow_btn(Canvas* c, int x, int y, int w, int h, bool sel, const char* label) {
    canvas_set_color(c, ColorBlack);
    if(sel) {
        canvas_draw_rbox(c, x, y, w, h, 3);
    } else {
        canvas_draw_rframe(c, x, y, w, h, 3);
    }
    Color fg = sel ? ColorWhite : ColorBlack;
    canvas_set_color(c, fg);
    int cy = y + h / 2;
    int la = x + 5, ra = x + w - 5;
    for(int j = 0; j <= 3; j++) {
        canvas_draw_line(c, la + j, cy - j, la + j, cy + j);
        canvas_draw_line(c, ra - j, cy - j, ra - j, cy + j);
    }
    canvas_draw_str_aligned(c, x + w / 2, cy, AlignCenter, AlignCenter, label);
    canvas_set_color(c, ColorBlack);
}

static void rb_draw_sel(Canvas* c, int y, const char* label) {
    canvas_set_font(c, FontSecondary);
    int lw = canvas_string_width(c, label);
    int bw = lw + 16;
    int x = (128 - bw) / 2;
    canvas_set_color(c, ColorBlack);
    canvas_draw_rbox(c, x, y, bw, RB_BTN_H, 3);
    canvas_set_color(c, ColorWhite);
    canvas_draw_str_aligned(c, x + bw / 2, y + RB_BTN_H / 2, AlignCenter, AlignCenter, label);
    canvas_set_color(c, ColorBlack);
    canvas_set_font(c, FontPrimary);
    canvas_draw_str_aligned(c, x - 3, y + RB_BTN_H / 2, AlignRight, AlignCenter, "<");
    canvas_draw_str_aligned(c, x + bw + 3, y + RB_BTN_H / 2, AlignLeft, AlignCenter, ">");
}

static void draw_start(Canvas* c, RbApp* app) {
    canvas_set_font(c, FontPrimary);
    canvas_draw_str_aligned(c, 64, 7, AlignCenter, AlignTop, "Rollback");
    canvas_set_font(c, FontSecondary);
    canvas_draw_str_aligned(c, 64, 23, AlignCenter, AlignTop, "Capture fob presses");
    canvas_draw_str_aligned(c, 64, 33, AlignCenter, AlignTop, "to roll back a code.");
    const char* opts[3] = {"Open", "Start", "Manual"};
    int sel = app->start_sel;
    if(sel < 0) sel = 0;
    if(sel > 2) sel = 2;
    rb_draw_sel(c, 50, opts[sel]);
}

static void draw_manual(Canvas* c, RbApp* app) {
    canvas_set_font(c, FontPrimary);
    canvas_draw_str_aligned(c, 64, 7, AlignCenter, AlignTop, "Manual Setup");
    canvas_set_font(c, FontSecondary);
    char l1[28], l2[28];
    snprintf(l1, sizeof(l1), "Freq: %s MHz", RB_FREQS[app->man_freq].name);
    snprintf(l2, sizeof(l2), "Mod: %s", RB_MODS[app->man_mod].name);
    rb_arrow_btn(c, 3, 18, 122, 14, app->man_sel == 0, l1);
    rb_arrow_btn(c, 3, 34, 122, 14, app->man_sel == 1, l2);
    rb_draw_ok_button(c, 50, "Record", true, 0);
}

static void rb_plain_btn(Canvas* c, int x, int y, int w, int h, const char* label) {
    canvas_set_color(c, ColorBlack);
    canvas_draw_rframe(c, x, y, w, h, 3);
    canvas_draw_str_aligned(c, x + w / 2, y + h / 2, AlignCenter, AlignCenter, label);
}

static void draw_detect(Canvas* c, RbApp* app) {
    RbDetectState st = app->detect_state;
    canvas_set_font(c, FontPrimary);
    const char* hdr = (st == RbDetectFound) ? "Detected!" : "Detecting...";
    canvas_draw_str_aligned(c, 64, 7, AlignCenter, AlignTop, hdr);
    canvas_set_font(c, FontSecondary);
    char l1[28], l2[28];
    if(st == RbDetectFound) {
        snprintf(l1, sizeof(l1), "Freq: %s MHz", app->freq_name);
        snprintf(l2, sizeof(l2), "Mod: %s", RB_MODS[app->locked_mod].name);
    } else {
        snprintf(l1, sizeof(l1), "Freq: CHECK");
        snprintf(l2, sizeof(l2), "Mod: CHECK");
    }
    rb_plain_btn(c, 3, 18, 122, 14, l1);
    rb_plain_btn(c, 3, 34, 122, 14, l2);
    if(st == RbDetectFound) {
        rb_draw_ok_button(c, 50, "Record", true, 0);
    } else {
        canvas_draw_str_aligned(c, 64, 57, AlignCenter, AlignCenter, "Press your fob");
    }
}

static void rb_tri_down(Canvas* c, int x, int y) {
    canvas_draw_line(c, x, y, x + 6, y);
    canvas_draw_line(c, x + 1, y + 1, x + 5, y + 1);
    canvas_draw_line(c, x + 2, y + 2, x + 4, y + 2);
    canvas_draw_dot(c, x + 3, y + 3);
}

static void rb_tri_up(Canvas* c, int x, int y) {
    canvas_draw_dot(c, x + 3, y);
    canvas_draw_line(c, x + 2, y + 1, x + 4, y + 1);
    canvas_draw_line(c, x + 1, y + 2, x + 5, y + 2);
    canvas_draw_line(c, x, y + 3, x + 6, y + 3);
}

static void rb_tri_left(Canvas* c, int x, int y) {
    canvas_draw_dot(c, x, y + 3);
    canvas_draw_line(c, x + 1, y + 2, x + 1, y + 4);
    canvas_draw_line(c, x + 2, y + 1, x + 2, y + 5);
    canvas_draw_line(c, x + 3, y, x + 3, y + 6);
}

static void rb_tri_right(Canvas* c, int x, int y) {
    canvas_draw_line(c, x, y, x, y + 6);
    canvas_draw_line(c, x + 1, y + 1, x + 1, y + 5);
    canvas_draw_line(c, x + 2, y + 2, x + 2, y + 4);
    canvas_draw_dot(c, x + 3, y + 3);
}

static void rb_draw_bin(Canvas* c, int bx, int by) {
    canvas_draw_line(c, bx, by + 1, bx + 6, by + 1);
    canvas_draw_line(c, bx + 2, by - 1, bx + 4, by - 1);
    canvas_draw_line(c, bx + 1, by + 2, bx + 1, by + 8);
    canvas_draw_line(c, bx + 5, by + 2, bx + 5, by + 8);
    canvas_draw_line(c, bx + 1, by + 8, bx + 5, by + 8);
    canvas_draw_line(c, bx + 3, by + 2, bx + 3, by + 7);
}

static void rb_draw_down_bin(Canvas* c, int x, int y) {
    rb_tri_down(c, x, y + 2);
    rb_draw_bin(c, x + 10, y + 1);
}

static void rb_draw_up_save(Canvas* c, int x, int y) {
    rb_tri_up(c, x, y + 2);
    int fx = x + 10, fy = y - 1;
    canvas_draw_rframe(c, fx, fy, 9, 11, 1);
    canvas_draw_line(c, fx + 2, fy, fx + 2, fy + 3);
    canvas_draw_line(c, fx + 7, fy, fx + 7, fy + 3);
    canvas_draw_line(c, fx + 2, fy + 3, fx + 7, fy + 3);
    canvas_draw_box(c, fx + 2, fy + 5, 5, 4);
}

static void draw_record(Canvas* c, RbApp* app) {
    canvas_set_font(c, FontPrimary);
    char hdr[40];
    const char* pr = (app->decoded && app->proto[0]) ? app->proto : "Rollback";
    if(app->count >= 2) {
        snprintf(hdr, sizeof(hdr), "%s x%d", pr, app->count);
    } else {
        snprintf(hdr, sizeof(hdr), "%s", pr);
    }
    canvas_draw_str_aligned(c, 64, 8, AlignCenter, AlignTop, hdr);
    canvas_set_font(c, FontSecondary);
    char info[40];
    snprintf(info, sizeof(info), "%s MHz %s", app->freq_name, RB_MODS[app->locked_mod].name);
    canvas_draw_str_aligned(c, 64, 19, AlignCenter, AlignTop, info);
    rb_draw_pill(c, app, false, RB_MAX_PRESSES, 0, app->count);
    if(app->count >= 1) {
        canvas_set_color(c, ColorBlack);
        canvas_draw_rbox(c, 2, 49, 30, 14, 3);
        canvas_set_color(c, ColorWhite);
        rb_draw_down_bin(c, 9, 51);
        canvas_set_color(c, ColorBlack);
    }
    canvas_set_color(c, ColorBlack);
    canvas_draw_rbox(c, 96, 49, 30, 14, 3);
    canvas_set_color(c, ColorWhite);
    rb_draw_up_save(c, 101, 51);
    canvas_set_color(c, ColorBlack);
    if(app->count >= RB_MIN_PRESSES) {
        rb_draw_ok_button(c, 49, "Done", true, 0);
    }
}

static void draw_final(Canvas* c, RbApp* app) {
    canvas_set_font(c, FontPrimary);
    char hdr[40];
    const char* pr = (app->decoded && app->proto[0]) ? app->proto : "Rollback";
    if(app->mode == RbModeReplay) {
        snprintf(hdr, sizeof(hdr), "%s Replay", pr);
    } else {
        snprintf(hdr, sizeof(hdr), "%s x%d", pr, app->count);
    }
    canvas_draw_str_aligned(c, 64, 8, AlignCenter, AlignTop, hdr);
    canvas_set_font(c, FontSecondary);
    char info[40];
    if(app->decoded && app->serial[0]) {
        snprintf(info, sizeof(info), "Sn:%s  %s", app->serial, app->freq_name);
    } else {
        snprintf(info, sizeof(info), "%s MHz %s", app->freq_name, RB_MODS[app->locked_mod].name);
    }
    canvas_draw_str_aligned(c, 64, 19, AlignCenter, AlignTop, info);
    rb_draw_pill(c, app, true, app->captured, 0, app->count);
    if(app->mode == RbModeReplay) {
        rb_two_btn(c, app->final_sel == 0, "Replay", "Save", 49);
    } else {
        const char* opts[3] = {"Rollback", "Save", "Edit"};
        int s = app->final_sel;
        if(s < 0) s = 0;
        if(s > 2) s = 2;
        rb_draw_sel(c, 49, opts[s]);
    }
}

static void draw_sending(Canvas* c, RbApp* app) {
    canvas_set_font(c, FontPrimary);
    canvas_draw_str_aligned(c, 64, 22, AlignCenter, AlignCenter, "Sending...");
    canvas_set_font(c, FontSecondary);
    char info[24];
    snprintf(info, sizeof(info), "%d signals", app->count);
    canvas_draw_str_aligned(c, 64, 42, AlignCenter, AlignCenter, info);
}

static void draw_saved(Canvas* c, RbApp* app) {
    canvas_set_font(c, FontPrimary);
    canvas_draw_str_aligned(c, 64, 8, AlignCenter, AlignTop, "Saved as:");
    canvas_set_font(c, FontSecondary);
    elements_scrollable_text_line_str(c, 64, 32, 124, app->save_base, app->anim / 3, false, true);
    canvas_draw_str_aligned(c, 64, 54, AlignCenter, AlignCenter, "OK / Back to return");
}

static void draw_error(Canvas* c, RbApp* app) {
    const char* msg = (app->error_rc == -3) ? "No signal seen" :
                      (app->error_rc == -2) ? "Not enough presses" : "Radio error";
    const char* hint = (app->error_rc == -3) ? "Try Manual / closer" : "Try again";
    canvas_set_font(c, FontPrimary);
    canvas_draw_str_aligned(c, 64, 8, AlignCenter, AlignTop, msg);
    canvas_set_font(c, FontSecondary);
    canvas_draw_str_aligned(c, 64, 30, AlignCenter, AlignCenter, hint);
    rb_two_btn(c, app->final_sel == 0, "Exit", "Retry", 50);
}

static void draw_loading(Canvas* c, RbApp* app) {
    (void)app;
    canvas_set_font(c, FontPrimary);
    canvas_draw_str_aligned(c, 64, 32, AlignCenter, AlignCenter, "Loading...");
}

static void rb_copy_file(const char* src, const char* dst) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    storage_simply_remove(storage, dst);
    storage_common_copy(storage, src, dst);
    furi_record_close(RECORD_STORAGE);
}

static void draw_edit(Canvas* c, RbApp* app) {
    int osel = (app->edit_sel >= 0 && app->edit_sel < app->edit_count) ?
                   app->edit_order[app->edit_sel] :
                   0;
    canvas_set_font(c, FontPrimary);
    if(app->edit_grab) {
        char h[20];
        snprintf(h, sizeof(h), "Moving #%d", osel + 1);
        canvas_draw_str_aligned(c, 64, 1, AlignCenter, AlignTop, h);
    } else {
        canvas_draw_str_aligned(c, 64, 1, AlignCenter, AlignTop, "Edit sequence");
    }
    int n = app->edit_count;
    if(n < 1) n = 1;
    int bw = 17, bh = 21, gap = 10;
    int total = n * bw + (n - 1) * gap;
    int bx0 = (128 - total) / 2;
    if(bx0 < 1) bx0 = 1;
    int by = 12;
    canvas_set_font(c, FontSecondary);
    for(int i = 0; i < n; i++) {
        int bx = bx0 + i * (bw + gap);
        bool sel = (i == app->edit_sel);
        int yoff = (sel && app->edit_grab) ? -3 : 0;
        canvas_set_color(c, ColorBlack);
        if(sel) {
            canvas_draw_rbox(c, bx, by + yoff, bw, bh, 3);
        } else {
            canvas_draw_rframe(c, bx, by + yoff, bw, bh, 3);
        }
        Color fg = sel ? ColorWhite : ColorBlack;
        rb_icon_lock(c, bx + bw / 2, by + yoff + 6, false, fg);
        canvas_set_color(c, fg);
        char num[12];
        snprintf(num, sizeof(num), "%d", app->edit_order[i] + 1);
        canvas_draw_str_aligned(c, bx + bw / 2, by + yoff + bh - 4, AlignCenter, AlignCenter, num);
        canvas_set_color(c, ColorBlack);
        if(sel && app->edit_grab) {
            int cy = by + yoff + bh / 2;
            if(i > 0) canvas_draw_str_aligned(c, bx - 6, cy, AlignCenter, AlignCenter, "<");
            if(i < n - 1)
                canvas_draw_str_aligned(c, bx + bw + 6, cy, AlignCenter, AlignCenter, ">");
        }
    }

    canvas_set_font(c, FontSecondary);
    char sig[24];
    snprintf(sig, sizeof(sig), "ID: %08lX", (unsigned long)app->edit_hash[osel]);
    canvas_draw_str_aligned(c, 64, 40, AlignCenter, AlignCenter, sig);

    int by2 = 47, bh2 = 15;
    const Icon* okic = &I_ButtonCenter_7x7;
    int iw = icon_get_width(okic), ih = icon_get_height(okic);
    const char* rlabel = app->edit_grab ? "Drop" : "Grab";
    int rw = iw + 3 + canvas_string_width(c, rlabel) + 10;
    int rx = 126 - rw;
    canvas_set_color(c, ColorBlack);
    canvas_draw_rbox(c, rx, by2, rw, bh2, 3);
    canvas_set_color(c, ColorWhite);
    canvas_draw_icon(c, rx + 5, by2 + (bh2 - ih) / 2, okic);
    canvas_draw_str_aligned(c, rx + 5 + iw + 3, by2 + bh2 / 2, AlignLeft, AlignCenter, rlabel);
    canvas_set_color(c, ColorBlack);

    if(app->edit_grab) {
        int lw = canvas_string_width(c, "Move");
        int bwl = 12 + 4 + lw + 10;
        canvas_draw_rbox(c, 2, by2, bwl, bh2, 3);
        canvas_set_color(c, ColorWhite);
        int cy = by2 + bh2 / 2;
        rb_tri_left(c, 7, cy - 3);
        rb_tri_right(c, 13, cy - 3);
        canvas_draw_str_aligned(c, 2 + 5 + 12 + 4, cy, AlignLeft, AlignCenter, "Move");
        canvas_set_color(c, ColorBlack);
    } else {
        int bwl = 7 + 3 + 9 + 10;
        canvas_draw_rbox(c, 2, by2, bwl, bh2, 3);
        canvas_set_color(c, ColorWhite);
        rb_tri_down(c, 7, by2 + bh2 / 2 - 2);
        rb_draw_bin(c, 18, by2 + bh2 / 2 - 3);
        canvas_set_color(c, ColorBlack);

        int hint_w = 4 + 10 + 4 + 9 + 4;
        int hx = (128 - hint_w) / 2;
        canvas_draw_rframe(c, hx, by2, hint_w, bh2, 3);
        canvas_draw_icon(c, hx + 4, by2 + (bh2 - 10) / 2, &I_back_10px);
        int fx = hx + 4 + 10 + 4, fy = by2 + (bh2 - 11) / 2;
        canvas_draw_rframe(c, fx, fy, 9, 11, 1);
        canvas_draw_line(c, fx + 2, fy, fx + 2, fy + 3);
        canvas_draw_line(c, fx + 7, fy, fx + 7, fy + 3);
        canvas_draw_line(c, fx + 2, fy + 3, fx + 7, fy + 3);
        canvas_draw_box(c, fx + 2, fy + 5, 5, 4);
    }
}

static void draw_cb(Canvas* c, void* ctx) {
    RbApp* app = ctx;
    furi_mutex_acquire(app->mutex, FuriWaitForever);
    RbScreen screen = app->screen;
    canvas_clear(c);
    switch(screen) {
    case RbScreenManual:   draw_manual(c, app); break;
    case RbScreenDetect:   draw_detect(c, app); break;
    case RbScreenRecord:   draw_record(c, app); break;
    case RbScreenFinal:    draw_final(c, app); break;
    case RbScreenSending:  draw_sending(c, app); break;
    case RbScreenSaved:    draw_saved(c, app); break;
    case RbScreenError:    draw_error(c, app); break;
    case RbScreenLoading:  draw_loading(c, app); break;
    case RbScreenEdit:     draw_edit(c, app); break;
    case RbScreenStart:
    default:               draw_start(c, app); break;
    }
    furi_mutex_release(app->mutex);
}

static void input_cb(InputEvent* event, void* ctx) {
    FuriMessageQueue* queue = ctx;
    furi_message_queue_put(queue, event, FuriWaitForever);
}

static int32_t rb_detect_worker(void* ctx) {
    RbApp* app = ctx;
    const SubGhzDevice* device = radio_device_loader_set(NULL, SubGhzRadioDeviceTypeExternalCC1101);
    if(!device) {
        rb_set_screen(app, RbScreenStart);
        return 0;
    }
    rb_detect(app, device);
    subghz_devices_idle(device);
    subghz_devices_sleep(device);
    radio_device_loader_end(device);
    if(!app->detect_accept) {
        rb_set_screen(app, RbScreenStart);
    }
    return 0;
}

static int32_t rb_record_worker(void* ctx) {
    RbApp* app = ctx;
    const SubGhzDevice* device = radio_device_loader_set(NULL, SubGhzRadioDeviceTypeExternalCC1101);
    if(!device) {
        app->error_rc = -1;
        rb_set_screen(app, RbScreenError);
        return 0;
    }

    Storage* st0 = furi_record_open(RECORD_STORAGE);
    storage_simply_remove(st0, RB_REC_PATH);
    storage_simply_remove(st0, RB_SEQ_PATH);
    furi_record_close(RECORD_STORAGE);

    int mod = app->locked_mod;
    uint32_t freq = app->locked_freq;

    rb_set_screen(app, RbScreenRecord);
    bool ok = rb_record(app, device, freq, mod);

    subghz_devices_idle(device);
    subghz_devices_sleep(device);
    radio_device_loader_end(device);

    if(app->merge_requested) {
        return 0;
    }

    if(app->cancel_requested) {
        rb_clear_accum(app);
        rb_set_screen(app, RbScreenStart);
        return 0;
    }

    if(!ok) {
        app->error_rc = -1;
        rb_set_screen(app, RbScreenError);
        return 0;
    }

    int want = (app->mode == RbModeReplay) ? 1 : RB_MAX_PRESSES;
    int seg = rb_build_sequence(app, want);

    int minp = (app->mode == RbModeReplay) ? 1 : RB_MIN_PRESSES;
    if(seg < minp) {
        app->error_rc = -2;
        rb_set_screen(app, RbScreenError);
        return 0;
    }
    furi_mutex_acquire(app->mutex, FuriWaitForever);
    app->captured = seg;
    app->count = seg;
    furi_mutex_release(app->mutex);
    rb_set_screen(app, RbScreenFinal);
    return 0;
}

static void rb_start_detect(RbApp* app) {
    if(app->worker) return;
    rb_clear_accum(app);
    app->cancel_requested = false;
    app->detect_accept = false;
    furi_mutex_acquire(app->mutex, FuriWaitForever);
    app->detect_state = RbDetectScanning;
    furi_mutex_release(app->mutex);
    if(!app->dev_inited) {
        subghz_devices_init();
        app->dev_inited = true;
    }
    rb_set_screen(app, RbScreenDetect);
    app->worker = furi_thread_alloc_ex("FoxRbDet", 2048, rb_detect_worker, app);
    furi_thread_start(app->worker);
}

static void rb_start_record(RbApp* app) {
    if(app->worker) return;
    app->total_bursts = 0;
    app->discard_mask = 0;
    app->finish_requested = false;
    app->cancel_requested = false;
    app->merge_requested = false;
    if(app->accum_count == 0) {
        app->count = 0;
        app->saved = false;
        app->decoded = false;
        app->mode = RbModeRollback;
        app->proto[0] = '\0';
        app->serial[0] = '\0';
        app->ref_set = false;
        memset(app->presses, 0, sizeof(app->presses));
    } else {
        app->count = app->accum_count;
    }
    if(!app->dev_inited) {
        subghz_devices_init();
        app->dev_inited = true;
    }
    app->worker = furi_thread_alloc_ex("FoxRbRec", 2048, rb_record_worker, app);
    furi_thread_start(app->worker);
}

static void rb_reap_worker(RbApp* app) {
    if(app->worker && furi_thread_get_state(app->worker) == FuriThreadStateStopped) {
        furi_thread_join(app->worker);
        furi_thread_free(app->worker);
        app->worker = NULL;
    }
}

static bool rb_read_sub_meta(const char* path, uint32_t* freq, char* preset, size_t psz) {
    *freq = 0;
    preset[0] = '\0';
    Storage* storage = furi_record_open(RECORD_STORAGE);
    Stream* in = file_stream_alloc(storage);
    FuriString* line = furi_string_alloc();
    bool got_freq = false;
    bool got_preset = false;
    if(file_stream_open(in, path, FSAM_READ, FSOM_OPEN_EXISTING)) {
        while(stream_read_line(in, line) && !(got_freq && got_preset)) {
            const char* str = furi_string_get_cstr(line);
            const char* fp = strstr(str, "Frequency:");
            if(fp) {
                *freq = (uint32_t)strtoul(fp + 10, NULL, 10);
                got_freq = true;
            }
            const char* pp = strstr(str, "Preset:");
            if(pp) {
                pp += 7;
                while(*pp == ' ') pp++;
                size_t i = 0;
                while(*pp && *pp != '\n' && *pp != '\r' && i < psz - 1) preset[i++] = *pp++;
                preset[i] = '\0';
                got_preset = true;
            }
        }
    }
    furi_string_free(line);
    file_stream_close(in);
    stream_free(in);
    furi_record_close(RECORD_STORAGE);
    return got_freq && got_preset;
}

static bool rb_file_has_raw(const char* path) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    Stream* in = file_stream_alloc(storage);
    FuriString* line = furi_string_alloc();
    bool has = false;
    if(file_stream_open(in, path, FSAM_READ, FSOM_OPEN_EXISTING)) {
        while(stream_read_line(in, line)) {
            if(strstr(furi_string_get_cstr(line), "RAW_Data:")) {
                has = true;
                break;
            }
        }
    }
    furi_string_free(line);
    file_stream_close(in);
    stream_free(in);
    furi_record_close(RECORD_STORAGE);
    return has;
}

static void rb_merge_msg(DialogsApp* dialogs, const char* header, const char* text) {
    DialogMessage* m = dialog_message_alloc();
    dialog_message_set_header(m, header, 64, 2, AlignCenter, AlignTop);
    dialog_message_set_text(m, text, 64, 34, AlignCenter, AlignCenter);
    dialog_message_set_buttons(m, NULL, "OK", NULL);
    dialog_message_show(dialogs, m);
    dialog_message_free(m);
}

static void rb_commit_live_to_accum(RbApp* app) {
    int live = app->total_bursts - __builtin_popcount(app->discard_mask);
    if(live > 0) {
        const char* preset = rb_preset_name(RB_MODS[app->locked_mod].preset);
        bool app_mode = (app->accum_count > 0);
        int wrote = rb_segment_presses(
            RB_REC_PATH, RB_ACCUM_PATH, 0, live, app->discard_mask, app->locked_freq, preset,
            app_mode, app_mode, app, 1);
        if(wrote > 0) app->accum_count += wrote;
    }
    app->total_bursts = 0;
    app->discard_mask = 0;
    Storage* st = furi_record_open(RECORD_STORAGE);
    storage_simply_remove(st, RB_REC_PATH);
    furi_record_close(RECORD_STORAGE);
    app->count = app->accum_count;
}

static RbMergeRc rb_merge_file(RbApp* app, const char* file_path, int* added_out) {
    *added_out = 0;
    uint32_t ffreq = 0;
    char fpreset[48] = {0};
    if(!rb_read_sub_meta(file_path, &ffreq, fpreset, sizeof(fpreset))) return RbMergeErr;
    const char* mypreset = rb_preset_name(RB_MODS[app->locked_mod].preset);
    if(ffreq != app->locked_freq || strcmp(fpreset, mypreset) != 0) return RbMergeFreq;
    if(!rb_file_has_raw(file_path)) return RbMergeNotRaw;
    int spots = RB_MAX_PRESSES - app->count;
    if(spots <= 0) return RbMergeFull;
    app->sig_rejects = 0;
    bool app_mode = (app->accum_count > 0);
    int added = rb_segment_presses(
        file_path, RB_ACCUM_PATH, 0, spots, 0, app->locked_freq, mypreset, app_mode, app_mode,
        app, 2);
    if(added < 0) added = 0;
    app->accum_count += added;
    app->count = app->accum_count;
    *added_out = added;
    if(added == 0) return RbMergeNone;
    return RbMergeOk;
}

static void rb_classify_accum(RbApp* app) {
    SubGhzEnvironment* env = subghz_environment_alloc();
    subghz_environment_set_protocol_registry(env, &subghz_protocol_registry);
    SubGhzReceiver* receiver = subghz_receiver_alloc_init(env);
    subghz_receiver_set_filter(receiver, SubGhzProtocolFlag_Decodable);
    RbRecFeed feed;
    memset(&feed, 0, sizeof(feed));
    feed.app = app;
    feed.receiver = receiver;
    subghz_receiver_set_rx_callback(receiver, rb_rec_rx_cb, &feed);

    Storage* storage = furi_record_open(RECORD_STORAGE);
    Stream* in = file_stream_alloc(storage);
    FuriString* line = furi_string_alloc();
    if(file_stream_open(in, RB_ACCUM_PATH, FSAM_READ, FSOM_OPEN_EXISTING)) {
        while(stream_read_line(in, line)) {
            char* rd = strstr(furi_string_get_cstr(line), "RAW_Data:");
            if(!rd) continue;
            char* p = strchr(rd, ' ');
            int32_t d;
            while(p && strint_to_int32(p, &p, &d, 10) == StrintParseNoError) {
                subghz_receiver_decode(receiver, d > 0, (uint32_t)(d < 0 ? -d : d));
                if(*p == ',') p++;
            }
        }
    }
    furi_string_free(line);
    file_stream_close(in);
    stream_free(in);
    furi_record_close(RECORD_STORAGE);

    subghz_receiver_free(receiver);
    subghz_environment_free(env);
}

static void rb_do_file_merge(RbApp* app, bool from_open) {
    if(app->worker) {
        furi_mutex_acquire(app->mutex, FuriWaitForever);
        app->merge_requested = true;
        furi_mutex_release(app->mutex);
        uint32_t t0 = furi_get_tick();
        while(app->worker && (furi_get_tick() - t0) < furi_ms_to_ticks(4000)) {
            rb_reap_worker(app);
            furi_delay_ms(10);
        }
        furi_mutex_acquire(app->mutex, FuriWaitForever);
        app->merge_requested = false;
        furi_mutex_release(app->mutex);
        rb_commit_live_to_accum(app);
    }

    rb_set_screen(app, RbScreenLoading);
    DialogsApp* dialogs = furi_record_open(RECORD_DIALOGS);
    FuriString* sel = furi_string_alloc_set(RB_SAVE_DIR);
    DialogsFileBrowserOptions opts;
    dialog_file_browser_set_basic_options(&opts, ".sub", NULL);
    opts.base_path = RB_SAVE_DIR;
    bool chosen = dialog_file_browser_show(dialogs, sel, sel, &opts);

    if(chosen) {
        const char* path = furi_string_get_cstr(sel);
        bool meta_ok = true;
        if(from_open) {
            uint32_t ff = 0;
            char fp[48] = {0};
            if(rb_read_sub_meta(path, &ff, fp, sizeof(fp))) {
                int mi = -1;
                for(int i = 0; i < RB_MOD_COUNT; i++) {
                    if(strcmp(fp, rb_preset_name(RB_MODS[i].preset)) == 0) {
                        mi = i;
                        break;
                    }
                }
                int fi = -1;
                for(int i = 0; i < RB_FREQ_COUNT; i++) {
                    if(RB_FREQS[i].freq == ff) {
                        fi = i;
                        break;
                    }
                }
                if(mi >= 0) {
                    rb_clear_accum(app);
                    furi_mutex_acquire(app->mutex, FuriWaitForever);
                    app->locked_freq = ff;
                    app->locked_mod = mi;
                    if(fi >= 0) {
                        strncpy(app->freq_name, RB_FREQS[fi].name, sizeof(app->freq_name) - 1);
                        app->freq_name[sizeof(app->freq_name) - 1] = '\0';
                    } else {
                        snprintf(
                            app->freq_name, sizeof(app->freq_name), "%lu",
                            (unsigned long)(ff / 1000000));
                    }
                    app->preset_locked = true;
                    app->mode = RbModeRollback;
                    furi_mutex_release(app->mutex);
                } else {
                    meta_ok = false;
                }
            } else {
                meta_ok = false;
            }
        }

        if(!meta_ok) {
            rb_merge_msg(dialogs, "Open", "Unsupported\nfreq / preset");
        } else {
            int added = 0;
            RbMergeRc rc = rb_merge_file(app, path, &added);
            char body[64];
            if(rc == RbMergeErr) {
                snprintf(body, sizeof(body), "Can't read\nfile");
            } else if(rc == RbMergeFreq) {
                snprintf(body, sizeof(body), "Different\nfreq / mod");
            } else if(rc == RbMergeNotRaw) {
                snprintf(body, sizeof(body), "Not a RAW\ncapture");
            } else if(rc == RbMergeFull) {
                snprintf(body, sizeof(body), "Already full\n(5 presses)");
            } else if(added == 0) {
                snprintf(body, sizeof(body), "No matching\nsignal type");
            } else if(app->sig_rejects > 0) {
                snprintf(body, sizeof(body), "Added %d\n(%d wrong type)", added, app->sig_rejects);
            } else {
                snprintf(body, sizeof(body), "Added %d press%s", added, added == 1 ? "" : "es");
            }
            rb_merge_msg(dialogs, "File merge", body);
        }
    }

    furi_string_free(sel);
    furi_record_close(RECORD_DIALOGS);

    furi_mutex_acquire(app->mutex, FuriWaitForever);
    int cnt = app->count;
    furi_mutex_release(app->mutex);

    if(cnt > 0) rb_classify_accum(app);

    if(cnt > 0 && app->mode == RbModeReplay) {
        int seg = rb_build_sequence(app, 1);
        furi_mutex_acquire(app->mutex, FuriWaitForever);
        app->captured = seg;
        app->count = seg;
        furi_mutex_release(app->mutex);
        rb_set_screen(app, RbScreenFinal);
    } else if(cnt >= RB_MAX_PRESSES) {
        int seg = rb_build_sequence(app, cnt);
        furi_mutex_acquire(app->mutex, FuriWaitForever);
        app->captured = seg;
        app->count = seg;
        furi_mutex_release(app->mutex);
        rb_set_screen(app, RbScreenFinal);
    } else if(cnt > 0) {
        rb_start_record(app);
    } else {
        rb_clear_accum(app);
        rb_set_screen(app, RbScreenStart);
    }
}

static void rb_edit_hashes(RbApp* app) {
    for(int i = 0; i < RB_MAX_PRESSES; i++) app->edit_hash[i] = 0;
    Storage* storage = furi_record_open(RECORD_STORAGE);
    Stream* in = file_stream_alloc(storage);
    FuriString* line = furi_string_alloc();
    int pi = 0;
    int edges = 0;
    bool in_burst = false;
    uint32_t h = 2166136261u;
    if(file_stream_open(in, RB_ACCUM_PATH, FSAM_READ, FSOM_OPEN_EXISTING)) {
        while(stream_read_line(in, line)) {
            char* rd = strstr(furi_string_get_cstr(line), "RAW_Data:");
            if(!rd) continue;
            char* p = strchr(rd, ' ');
            int32_t d;
            while(p && strint_to_int32(p, &p, &d, 10) == StrintParseNoError) {
                bool is_gap = (d < 0) && (-d >= RB_PRESS_GAP_US);
                if(is_gap) {
                    if(in_burst && edges >= RB_MIN_EDGES && pi < RB_MAX_PRESSES) {
                        app->edit_hash[pi] = h;
                        pi++;
                    }
                    in_burst = false;
                    edges = 0;
                    h = 2166136261u;
                } else {
                    in_burst = true;
                    edges++;
                    h = (h ^ (uint32_t)d) * 16777619u;
                }
                if(*p == ',') p++;
            }
        }
        if(in_burst && edges >= RB_MIN_EDGES && pi < RB_MAX_PRESSES) app->edit_hash[pi] = h;
    }
    furi_string_free(line);
    file_stream_close(in);
    stream_free(in);
    furi_record_close(RECORD_STORAGE);
}

static void rb_edit_enter(RbApp* app) {
    rb_commit_live_to_accum(app);
    int use = app->count;
    if(use > app->accum_count) use = app->accum_count;
    if(use > RB_MAX_PRESSES) use = RB_MAX_PRESSES;
    if(use < 1) use = 1;
    app->edit_count = use;
    for(int i = 0; i < app->edit_count; i++) app->edit_order[i] = (uint8_t)i;
    app->edit_sel = 0;
    app->edit_grab = false;
    rb_edit_hashes(app);
}

static void rb_edit_apply(RbApp* app) {
    if(app->edit_count < 1) return;
    uint32_t freq = app->locked_freq;
    const char* preset = rb_preset_name(RB_MODS[app->locked_mod].preset);
    Storage* st0 = furi_record_open(RECORD_STORAGE);
    storage_simply_remove(st0, RB_EDIT_PATH);
    furi_record_close(RECORD_STORAGE);
    for(int i = 0; i < app->edit_count; i++) {
        bool create = (i == 0);
        rb_segment_presses(
            RB_ACCUM_PATH, RB_EDIT_PATH, app->edit_order[i], 1, 0, freq, preset, !create,
            !create, NULL, 0);
    }
    rb_copy_file(RB_EDIT_PATH, RB_ACCUM_PATH);
    Storage* st = furi_record_open(RECORD_STORAGE);
    storage_simply_remove(st, RB_EDIT_PATH);
    furi_record_close(RECORD_STORAGE);
    app->accum_count = app->edit_count;
    app->captured = app->edit_count;
    app->count = app->edit_count;
    rb_build_sequence(app, app->count);
}

static bool rb_seed_decoded(RbApp* app, const char* path) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    FlipperFormat* ff = flipper_format_file_alloc(storage);
    FuriString* proto = furi_string_alloc();
    int32_t* burst = malloc(sizeof(int32_t) * RB_MAX_EDGES);
    int bc = 0;
    bool ok = false;
    do {
        if(!burst) break;
        if(!flipper_format_file_open_existing(ff, path)) break;
        if(!flipper_format_read_string(ff, "Protocol", proto)) break;
        SubGhzEnvironment* env = subghz_environment_alloc();
        subghz_environment_set_protocol_registry(env, &subghz_protocol_registry);
        SubGhzTransmitter* tx = subghz_transmitter_alloc_init(env, furi_string_get_cstr(proto));
        if(tx) {
            flipper_format_rewind(ff);
            if(subghz_transmitter_deserialize(tx, ff) == SubGhzProtocolStatusOk) {
                while(bc < RB_MAX_EDGES) {
                    LevelDuration ld = subghz_transmitter_yield(tx);
                    if(level_duration_is_reset(ld)) break;
                    uint32_t d = level_duration_get_duration(ld);
                    if(d > (uint32_t)RB_RAW_CLAMP_US) d = (uint32_t)RB_RAW_CLAMP_US;
                    bool lvl = level_duration_get_level(ld);
                    burst[bc++] = lvl ? (int32_t)d : -(int32_t)d;
                }
                ok = (bc >= RB_MIN_EDGES);
            }
            subghz_transmitter_free(tx);
        }
        subghz_environment_free(env);
    } while(0);
    flipper_format_free(ff);
    furi_record_close(RECORD_STORAGE);
    furi_string_free(proto);

    if(ok) {
        Storage* st = furi_record_open(RECORD_STORAGE);
        Stream* out = file_stream_alloc(st);
        if(file_stream_open(out, RB_ACCUM_PATH, FSAM_WRITE, FSOM_CREATE_ALWAYS)) {
            FuriString* row = furi_string_alloc();
            furi_string_printf(
                row,
                "Filetype: Flipper SubGhz RAW File\nVersion: 1\nFrequency: %lu\nPreset: %s\nProtocol: RAW\nRAW_Data:",
                (unsigned long)app->locked_freq,
                rb_preset_name(RB_MODS[app->locked_mod].preset));
            for(int i = 0; i < bc; i++) furi_string_cat_printf(row, " %ld", (long)burst[i]);
            furi_string_cat_str(row, "\n");
            stream_write_string(out, row);
            furi_string_free(row);
            int te = 0, mean = 0;
            rb_burst_sig(burst, bc, &te, &mean);
            app->ref_te = te;
            app->ref_mean = mean;
            app->ref_set = true;
            app->accum_count = 1;
        } else {
            ok = false;
        }
        file_stream_close(out);
        stream_free(out);
        furi_record_close(RECORD_STORAGE);
    }
    if(burst) free(burst);
    return ok;
}

static void rb_seed_entry(RbApp* app, const char* path) {
    uint32_t ff = 0;
    char fp[48] = {0};
    if(!rb_read_sub_meta(path, &ff, fp, sizeof(fp))) return;
    int mi = -1;
    for(int i = 0; i < RB_MOD_COUNT; i++) {
        if(strcmp(fp, rb_preset_name(RB_MODS[i].preset)) == 0) {
            mi = i;
            break;
        }
    }
    if(mi < 0) return;
    int fi = -1;
    for(int i = 0; i < RB_FREQ_COUNT; i++) {
        if(RB_FREQS[i].freq == ff) {
            fi = i;
            break;
        }
    }
    rb_clear_accum(app);
    app->locked_freq = ff;
    app->locked_mod = mi;
    app->preset_locked = true;
    app->mode = RbModeRollback;
    if(fi >= 0) {
        strncpy(app->freq_name, RB_FREQS[fi].name, sizeof(app->freq_name) - 1);
        app->freq_name[sizeof(app->freq_name) - 1] = '\0';
    } else {
        snprintf(
            app->freq_name, sizeof(app->freq_name), "%lu", (unsigned long)(ff / 1000000));
    }
    if(!app->dev_inited) {
        subghz_devices_init();
        app->dev_inited = true;
    }
    if(rb_file_has_raw(path)) {
        int added = 0;
        rb_merge_file(app, path, &added);
    } else {
        rb_seed_decoded(app, path);
    }
    Storage* st = furi_record_open(RECORD_STORAGE);
    storage_simply_remove(st, path);
    furi_record_close(RECORD_STORAGE);

    app->count = app->accum_count;
    if(app->accum_count > 0) rb_classify_accum(app);

    if(app->accum_count > 0 && app->mode == RbModeReplay) {
        int seg = rb_build_sequence(app, 1);
        app->captured = seg;
        app->count = seg;
        rb_set_screen(app, RbScreenFinal);
    } else if(app->accum_count >= RB_MAX_PRESSES) {
        int seg = rb_build_sequence(app, app->accum_count);
        app->captured = seg;
        app->count = seg;
        rb_set_screen(app, RbScreenFinal);
    } else if(app->accum_count > 0) {
        rb_start_record(app);
    }
}

static RbApp* rb_alloc(void) {
    RbApp* app = malloc(sizeof(RbApp));
    memset(app, 0, sizeof(*app));
    app->mutex = furi_mutex_alloc(FuriMutexTypeNormal);
    app->screen = RbScreenStart;
    app->recommended = 3;
    app->start_sel = 1;
    app->man_freq = 0;
    app->man_mod = 0;
    app->notifications = furi_record_open(RECORD_NOTIFICATION);
    app->gui = furi_record_open(RECORD_GUI);
    app->view_port = view_port_alloc();
    app->input_queue = furi_message_queue_alloc(8, sizeof(InputEvent));
    app->text_input = text_input_alloc();
    view_port_draw_callback_set(app->view_port, draw_cb, app);
    view_port_input_callback_set(app->view_port, input_cb, app->input_queue);
    gui_add_view_port(app->gui, app->view_port, GuiLayerFullscreen);
    return app;
}

static void rb_free(RbApp* app) {
    if(app->worker) {
        furi_thread_join(app->worker);
        furi_thread_free(app->worker);
    }
    notification_message(app->notifications, &sequence_blink_stop);
    if(app->view_holder) {
        view_holder_set_view(app->view_holder, NULL);
        view_holder_free(app->view_holder);
    }
    text_input_free(app->text_input);
    gui_remove_view_port(app->gui, app->view_port);
    view_port_free(app->view_port);
    furi_message_queue_free(app->input_queue);
    furi_record_close(RECORD_GUI);
    furi_record_close(RECORD_NOTIFICATION);
    furi_mutex_free(app->mutex);
    free(app);
}

int32_t fox_subghz_rollback_app(void* p) {
    const char* launch_args = (const char*)p;
    bool from_subghz = (launch_args != NULL && launch_args[0] != '\0');
    bool has_seed = (launch_args != NULL && launch_args[0] == '/');
    RbApp* app = rb_alloc();
    {
        Storage* mkst = furi_record_open(RECORD_STORAGE);
        storage_simply_mkdir(mkst, EXT_PATH("apps_data"));
        storage_simply_mkdir(mkst, EXT_PATH("apps_data/subghz"));
        furi_record_close(RECORD_STORAGE);
    }
    if(has_seed) {
        app->screen = RbScreenLoading;
        view_port_update(app->view_port);
        rb_seed_entry(app, launch_args);
    }

    InputEvent event;
    while(!app->exit_requested) {
        rb_reap_worker(app);
        if(app->detect_accept && !app->worker) {
            app->detect_accept = false;
            rb_start_record(app);
        }
        if(app->kb_active) {
            if(app->kb_commit) {
                bool ok = rb_save_as(app, app->kb_buf);
                rb_hide_keyboard(app);
                furi_mutex_acquire(app->mutex, FuriWaitForever);
                app->saved = ok;
                app->screen = ok ? RbScreenSaved : RbScreenFinal;
                furi_mutex_release(app->mutex);
            } else if(app->kb_cancel) {
                rb_hide_keyboard(app);
                rb_set_screen(app, RbScreenFinal);
            } else {
                furi_delay_ms(20);
                continue;
            }
        }
        if(furi_message_queue_get(app->input_queue, &event, 100) == FuriStatusOk) {
            if(event.type == InputTypeShort) {
                furi_mutex_acquire(app->mutex, FuriWaitForever);
                RbScreen screen = app->screen;
                furi_mutex_release(app->mutex);

                if(event.key == InputKeyBack) {
                    if(screen == RbScreenStart) {
                        app->exit_requested = true;
                    } else if(screen == RbScreenManual) {
                        rb_set_screen(app, RbScreenStart);
                    } else if(screen == RbScreenFinal || screen == RbScreenError) {
                        app->preset_locked = false;
                        rb_clear_accum(app);
                        rb_set_screen(app, RbScreenStart);
                    } else if(screen == RbScreenSaved) {
                        rb_set_screen(app, RbScreenFinal);
                    } else if(screen == RbScreenEdit) {
                        rb_edit_apply(app);
                        rb_set_screen(app, RbScreenFinal);
                    } else if(screen == RbScreenRecord) {
                        furi_mutex_acquire(app->mutex, FuriWaitForever);
                        app->cancel_requested = true;
                        furi_mutex_release(app->mutex);
                    } else if(screen == RbScreenDetect) {
                        furi_mutex_acquire(app->mutex, FuriWaitForever);
                        app->cancel_requested = true;
                        furi_mutex_release(app->mutex);
                    }
                } else if(event.key == InputKeyOk) {
                    if(screen == RbScreenStart) {
                        furi_mutex_acquire(app->mutex, FuriWaitForever);
                        int s = app->start_sel;
                        furi_mutex_release(app->mutex);
                        if(s == 1) {
                            app->preset_locked = false;
                            rb_start_detect(app);
                        } else if(s == 2) {
                            rb_set_screen(app, RbScreenManual);
                        } else if(s == 0) {
                            rb_do_file_merge(app, true);
                        }
                    } else if(screen == RbScreenManual) {
                        furi_mutex_acquire(app->mutex, FuriWaitForever);
                        app->locked_freq = RB_FREQS[app->man_freq].freq;
                        strncpy(app->freq_name, RB_FREQS[app->man_freq].name, sizeof(app->freq_name) - 1);
                        app->freq_name[sizeof(app->freq_name) - 1] = '\0';
                        app->locked_mod = app->man_mod;
                        app->preset_locked = true;
                        furi_mutex_release(app->mutex);
                        rb_start_record(app);
                    } else if(screen == RbScreenDetect) {
                        furi_mutex_acquire(app->mutex, FuriWaitForever);
                        if(app->detect_state == RbDetectFound) {
                            app->detect_accept = true;
                            app->cancel_requested = true;
                        }
                        furi_mutex_release(app->mutex);
                    } else if(screen == RbScreenRecord) {
                        furi_mutex_acquire(app->mutex, FuriWaitForever);
                        if(app->count >= RB_MIN_PRESSES) app->finish_requested = true;
                        furi_mutex_release(app->mutex);
                    } else if(screen == RbScreenFinal) {
                        furi_mutex_acquire(app->mutex, FuriWaitForever);
                        int sel = app->final_sel;
                        furi_mutex_release(app->mutex);
                        if(sel == 0) {
                            rb_resegment(app);
                            rb_set_screen(app, RbScreenSending);
                            view_port_update(app->view_port);
                            rb_transmit(app);
                            rb_set_screen(app, RbScreenFinal);
                        } else if(sel == 2) {
                            rb_edit_enter(app);
                            rb_set_screen(app, RbScreenEdit);
                        } else {
                            rb_resegment(app);
                            rb_build_name(app);
                            rb_show_keyboard(app);
                        }
                    } else if(screen == RbScreenSaved) {
                        rb_set_screen(app, RbScreenFinal);
                    } else if(screen == RbScreenEdit) {
                        furi_mutex_acquire(app->mutex, FuriWaitForever);
                        app->edit_grab = !app->edit_grab;
                        furi_mutex_release(app->mutex);
                    } else if(screen == RbScreenError) {
                        furi_mutex_acquire(app->mutex, FuriWaitForever);
                        int sel = app->final_sel;
                        furi_mutex_release(app->mutex);
                        if(sel == 0)
                            app->exit_requested = true;
                        else
                            rb_set_screen(app, RbScreenStart);
                    }
                } else if(event.key == InputKeyUp || event.key == InputKeyDown) {
                    if(screen == RbScreenManual) {
                        furi_mutex_acquire(app->mutex, FuriWaitForever);
                        app->man_sel = app->man_sel ? 0 : 1;
                        furi_mutex_release(app->mutex);
                    } else if(screen == RbScreenFinal) {
                        furi_mutex_acquire(app->mutex, FuriWaitForever);
                        if(event.key == InputKeyUp && app->count < app->captured) app->count++;
                        if(event.key == InputKeyDown && app->count > RB_MIN_PRESSES) app->count--;
                        furi_mutex_release(app->mutex);
                    } else if(screen == RbScreenRecord) {
                        if(event.key == InputKeyDown) {
                            furi_mutex_acquire(app->mutex, FuriWaitForever);
                            int live =
                                app->total_bursts - __builtin_popcount(app->discard_mask);
                            if(live > 0) {
                                for(int i = app->total_bursts - 1; i >= 0; i--) {
                                    if(!(app->discard_mask & (1u << i))) {
                                        app->discard_mask |= (1u << i);
                                        break;
                                    }
                                }
                            } else if(app->accum_count > 0) {
                                app->accum_count--;
                            }
                            app->count = app->accum_count + app->total_bursts -
                                         __builtin_popcount(app->discard_mask);
                            if(app->count == 0) app->ref_set = false;
                            furi_mutex_release(app->mutex);
                        } else if(event.key == InputKeyUp) {
                            rb_do_file_merge(app, false);
                        }
                    } else if(screen == RbScreenEdit) {
                        if(event.key == InputKeyDown) {
                            furi_mutex_acquire(app->mutex, FuriWaitForever);
                            if(!app->edit_grab && app->edit_count > 1) {
                                for(int i = app->edit_sel; i < app->edit_count - 1; i++)
                                    app->edit_order[i] = app->edit_order[i + 1];
                                app->edit_count--;
                                if(app->edit_sel >= app->edit_count)
                                    app->edit_sel = app->edit_count - 1;
                            }
                            furi_mutex_release(app->mutex);
                        }
                    }
                } else if(event.key == InputKeyLeft || event.key == InputKeyRight) {
                    int dir = (event.key == InputKeyRight) ? 1 : -1;
                    furi_mutex_acquire(app->mutex, FuriWaitForever);
                    if(screen == RbScreenStart) {
                        if(event.key == InputKeyLeft && app->start_sel > 0) app->start_sel--;
                        if(event.key == InputKeyRight && app->start_sel < 2) app->start_sel++;
                    } else if(screen == RbScreenFinal) {
                        int maxsel = (app->mode == RbModeReplay) ? 1 : 2;
                        if(event.key == InputKeyLeft && app->final_sel > 0) app->final_sel--;
                        if(event.key == InputKeyRight && app->final_sel < maxsel) app->final_sel++;
                    } else if(screen == RbScreenError) {
                        app->final_sel = (event.key == InputKeyLeft) ? 0 : 1;
                    } else if(screen == RbScreenManual) {
                        if(app->man_sel == 0) {
                            app->man_freq = (app->man_freq + dir + RB_FREQ_COUNT) % RB_FREQ_COUNT;
                        } else {
                            app->man_mod = (app->man_mod + dir + RB_MOD_COUNT) % RB_MOD_COUNT;
                        }
                    } else if(screen == RbScreenEdit) {
                        if(app->edit_grab) {
                            int j = app->edit_sel + dir;
                            if(j >= 0 && j < app->edit_count) {
                                uint8_t tmp = app->edit_order[app->edit_sel];
                                app->edit_order[app->edit_sel] = app->edit_order[j];
                                app->edit_order[j] = tmp;
                                app->edit_sel = j;
                            }
                        } else {
                            if(dir < 0 && app->edit_sel > 0) app->edit_sel--;
                            if(dir > 0 && app->edit_sel < app->edit_count - 1) app->edit_sel++;
                        }
                    }
                    furi_mutex_release(app->mutex);
                }
            }
        }
        app->anim++;
        view_port_update(app->view_port);
    }

    Storage* cleanup_st = furi_record_open(RECORD_STORAGE);
    storage_simply_remove(cleanup_st, RB_REC_PATH);
    storage_simply_remove(cleanup_st, RB_SEQ_PATH);
    furi_record_close(RECORD_STORAGE);

    bool dev_inited = app->dev_inited;
    rb_free(app);
    if(dev_inited) subghz_devices_deinit();

    if(from_subghz) {
        Loader* loader = furi_record_open(RECORD_LOADER);
        loader_enqueue_launch(loader, "Sub-GHz", NULL, LoaderDeferredLaunchFlagGui);
        furi_record_close(RECORD_LOADER);
    }
    return 0;
}
