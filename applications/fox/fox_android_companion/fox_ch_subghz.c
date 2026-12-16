#include "fox_ch_subghz.h"

#include <furi.h>
#include <furi_hal.h>
#include <storage/storage.h>
#include <subghz/devices/devices.h>
#include <lib/subghz/subghz_worker.h>
#include <lib/subghz/environment.h>
#include <lib/subghz/protocols/raw.h>
#include <lib/subghz/subghz_file_encoder_worker.h>
#include <lib/subghz/registry.h>
#include <lib/subghz/subghz_protocol_registry.h>

#include "helpers/radio_device_loader.h"
#include "fox_progress.h"
#include "fox_watchdog.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TAG "FoxSubghzIO"

#define FOX_RX_TMP_NAME "fox_io_rx"
#define FOX_RX_TMP_PATH EXT_PATH("subghz/fox_io_rx.sub")

#define FOX_RX_MARK EXT_PATH("apps_data/fox_companion/rx_live.txt")

#define FOX_RX_STOP EXT_PATH("apps_data/fox_companion/rx_stop.txt")

#define FOX_OUT_TXT     EXT_PATH("apps_data/fox_companion/out.txt")
#define FOX_STREAM_STOP EXT_PATH("apps_data/fox_companion/stop")
#define FOX_STREAM_HB   EXT_PATH("apps_data/fox_companion/hb")
#define FOX_STREAM_CAP  24000u
#define FOX_PRESET_FILE EXT_PATH("apps_data/fox_companion/preset.bin")
#define FOX_PRESET_CUSTOM 5

static FuriHalSubGhzPreset fox_preset_enum(int idx) {
    switch(idx) {
    case 0:
        return FuriHalSubGhzPresetOok270Async;
    case 2:
        return FuriHalSubGhzPreset2FSKDev238Async;
    case 3:
        return FuriHalSubGhzPreset2FSKDev476Async;
    default:
        return FuriHalSubGhzPresetOok650Async;
    }
}

static const uint8_t FOX_PRESET_PANDORA_2FSK[] = {
    0x02, 0x0D, 0x0B, 0x06, 0x08, 0x32, 0x07, 0x04, 0x14, 0x00, 0x13, 0x02, 0x12, 0x04,
    0x11, 0x83, 0x10, 0x67, 0x15, 0x47, 0x18, 0x18, 0x19, 0x16, 0x1D, 0x91, 0x1C, 0x00,
    0x1B, 0x07, 0x20, 0xFB, 0x22, 0x10, 0x21, 0x56, 0x00, 0x00, 0xC0, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00,
};

static uint8_t fox_custom_preset[128];
static size_t fox_custom_preset_len = 0;

static bool fox_read_custom_preset(void) {
    fox_custom_preset_len = 0;
    Storage* st = furi_record_open(RECORD_STORAGE);
    File* f = storage_file_alloc(st);
    if(storage_file_open(f, FOX_PRESET_FILE, FSAM_READ, FSOM_OPEN_EXISTING)) {
        fox_custom_preset_len = storage_file_read(f, fox_custom_preset, sizeof(fox_custom_preset));
        storage_file_close(f);
    }
    storage_file_free(f);
    furi_record_close(RECORD_STORAGE);
    return fox_custom_preset_len > 0;
}

static void fox_load_preset(const SubGhzDevice* device, int idx) {
    if(idx == 4) {
        subghz_devices_load_preset(
            device, FuriHalSubGhzPresetCustom, (uint8_t*)FOX_PRESET_PANDORA_2FSK);
    } else if(idx == FOX_PRESET_CUSTOM) {
        if(fox_read_custom_preset()) {
            subghz_devices_load_preset(device, FuriHalSubGhzPresetCustom, fox_custom_preset);
        } else {
            subghz_devices_load_preset(device, fox_preset_enum(1), NULL);
        }
    } else {
        subghz_devices_load_preset(device, fox_preset_enum(idx), NULL);
    }
}

static const char* fox_preset_name(int idx) {
    switch(idx) {
    case 0:
        return "AM270";
    case 2:
        return "FM238";
    case 3:
        return "FM476";
    case FOX_PRESET_CUSTOM:
        return "Custom";
    default:
        return "AM650";
    }
}

static const SubGhzDevice* fox_device_begin(int dev) {
    const SubGhzDevice* device = NULL;
    if(dev == 1 || dev == 2) {
        device = radio_device_loader_set(NULL, SubGhzRadioDeviceTypeExternalCC1101);
        if(device && radio_device_loader_is_external(device)) {
            return device;
        }
    } else {
        device = radio_device_loader_set(NULL, SubGhzRadioDeviceTypeInternal);
    }
    if(!device) device = subghz_devices_get_by_name(SUBGHZ_DEVICE_CC1101_INT_NAME);
    if(device) subghz_devices_begin(device);
    return device;
}

static void fox_device_end(const SubGhzDevice* device) {
    if(!device) return;
    subghz_devices_idle(device);
    subghz_devices_sleep(device);
    radio_device_loader_end(device);
}

static bool fox_copy_file(const char* src, const char* dst) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    bool ok = false;
    File* in = storage_file_alloc(storage);
    File* out = storage_file_alloc(storage);
    do {
        if(!storage_file_open(in, src, FSAM_READ, FSOM_OPEN_EXISTING)) break;
        if(!storage_file_open(out, dst, FSAM_WRITE, FSOM_CREATE_ALWAYS)) break;
        uint8_t buf[512];
        bool io_ok = true;
        while(true) {
            uint16_t rd = storage_file_read(in, buf, sizeof(buf));
            if(rd == 0) break;
            if(storage_file_write(out, buf, rd) != rd) {
                io_ok = false;
                break;
            }
            if(rd < sizeof(buf)) break;
        }
        ok = io_ok;
    } while(false);
    storage_file_close(in);
    storage_file_close(out);
    storage_file_free(in);
    storage_file_free(out);
    furi_record_close(RECORD_STORAGE);
    return ok;
}

static bool fox_do_rx(
    const SubGhzDevice* device,
    uint32_t freq,
    int preset_idx,
    uint32_t ms,
    const char* outpath,
    float rssi_threshold) {
    SubGhzEnvironment* env = subghz_environment_alloc();
    void* raw = subghz_protocol_decoder_raw_alloc(env);

    SubGhzWorker* worker = subghz_worker_alloc();
    subghz_worker_set_overrun_callback(
        worker, (SubGhzWorkerOverrunCallback)subghz_protocol_decoder_raw_reset);
    subghz_worker_set_pair_callback(
        worker, (SubGhzWorkerPairCallback)subghz_protocol_decoder_raw_feed);
    subghz_worker_set_context(worker, raw);

    SubGhzRadioPreset preset;
    preset.name = furi_string_alloc_set(fox_preset_name(preset_idx));
    preset.frequency = freq;
    preset.data = NULL;
    preset.data_size = 0;

    subghz_devices_reset(device);
    subghz_devices_idle(device);
    fox_load_preset(device, preset_idx);
    subghz_devices_set_frequency(device, freq);

    bool ok = subghz_protocol_raw_save_to_file_init((SubGhzProtocolDecoderRAW*)raw, FOX_RX_TMP_NAME, &preset);
    if(ok) {
        subghz_devices_start_async_rx(device, subghz_worker_rx_callback, worker);
        subghz_worker_start(worker);

        {
            Storage* mstg = furi_record_open(RECORD_STORAGE);
            File* mf = storage_file_alloc(mstg);
            if(storage_file_open(mf, FOX_RX_MARK, FSAM_WRITE, FSOM_CREATE_ALWAYS)) {
                storage_file_write(mf, "1", 1);
                storage_file_close(mf);
            }
            storage_file_free(mf);
            furi_record_close(RECORD_STORAGE);
        }

        FoxProgress* prog = fox_progress_begin("SubGHz\nOperation\nin Progress!");

        Storage* stop_stg = furi_record_open(RECORD_STORAGE);
        storage_simply_remove(stop_stg, FOX_RX_STOP);
        uint32_t start = furi_get_tick();

        bool paused = false;
        bool stop_req = false;
        uint8_t stop_check = 0;
        while((furi_get_tick() - start) < furi_ms_to_ticks(ms) && !fox_progress_cancelled(prog) &&
              !stop_req) {
            float rssi = subghz_devices_get_rssi(device);
            bool want_pause = rssi < rssi_threshold;
            if(want_pause != paused) {
                subghz_protocol_raw_save_to_file_pause((SubGhzProtocolDecoderRAW*)raw, want_pause);
                paused = want_pause;
            }
            if(++stop_check >= 5) {
                stop_check = 0;
                if(storage_file_exists(stop_stg, FOX_RX_STOP)) stop_req = true;
            }
            fox_progress_set(prog, (float)(furi_get_tick() - start) / (float)ms);
            fox_watchdog_kick();
            furi_delay_ms(20);
        }
        storage_simply_remove(stop_stg, FOX_RX_STOP);
        furi_record_close(RECORD_STORAGE);
        subghz_worker_stop(worker);
        subghz_devices_stop_async_rx(device);
        subghz_protocol_raw_save_to_file_stop((SubGhzProtocolDecoderRAW*)raw);
        ok = fox_copy_file(FOX_RX_TMP_PATH, outpath);
        Storage* tmp_storage = furi_record_open(RECORD_STORAGE);
        storage_simply_remove(tmp_storage, FOX_RX_TMP_PATH);
        furi_record_close(RECORD_STORAGE);
        fox_progress_end(prog);
    }

    furi_string_free(preset.name);
    subghz_worker_free(worker);
    subghz_protocol_decoder_raw_free(raw);
    subghz_environment_free(env);
    return ok;
}

static int32_t
    fox_do_tx(const SubGhzDevice* device, const char* path, uint32_t freq, int preset_idx) {
    subghz_devices_reset(device);
    subghz_devices_idle(device);
    fox_load_preset(device, preset_idx);
    subghz_devices_set_frequency(device, freq);

    SubGhzFileEncoderWorker* enc = subghz_file_encoder_worker_alloc();
    int32_t rc = 0;
    if(!subghz_file_encoder_worker_start(enc, path, subghz_devices_get_name(device))) {
        FURI_LOG_E(TAG, "tx: encoder worker failed to start: %s", path);
        rc = -4;
    } else {
        furi_delay_ms(100);
        if(subghz_devices_start_async_tx(
               device, subghz_file_encoder_worker_get_level_duration, enc)) {
            uint32_t t0 = furi_get_tick();
            bool done = false;
            while(true) {
                done = subghz_devices_is_async_complete_tx(device);
                if(done) break;
                fox_watchdog_kick();
                if((int32_t)(furi_get_tick() - t0) > (int32_t)furi_ms_to_ticks(8000u)) break;
                furi_delay_ms(20);
            }
            subghz_devices_stop_async_tx(device);
            if(done) {
                FURI_LOG_I(TAG, "tx: complete: %s", path);
            } else {
                FURI_LOG_E(TAG, "tx: async never completed within 8s: %s", path);
                rc = -5;
            }
        } else {
            FURI_LOG_E(TAG, "tx: start_async_tx failed: %s", path);
            rc = -2;
        }
        if(subghz_file_encoder_worker_is_running(enc)) subghz_file_encoder_worker_stop(enc);
    }
    subghz_file_encoder_worker_free(enc);
    subghz_devices_idle(device);
    return rc;
}

static bool fox_do_sweep(
    const SubGhzDevice* device,
    uint32_t start_hz,
    uint32_t stop_hz,
    uint32_t step_hz,
    const char* outpath,
    int passes) {
    if(step_hz == 0) step_hz = 1000000;
    if(stop_hz < start_hz) return false;

    subghz_devices_reset(device);
    subghz_devices_idle(device);
    fox_load_preset(device, 1);

    Storage* storage = furi_record_open(RECORD_STORAGE);
    FuriString* spec = furi_string_alloc();
    FuriString* stop_path = furi_string_alloc_printf("%s.stop", outpath);

    int pass = 0;
    while(true) {
        furi_string_reset(spec);
        for(uint32_t f = start_hz; f <= stop_hz; f += step_hz) {
            if(!subghz_devices_is_frequency_valid(device, f)) continue;
            subghz_devices_idle(device);
            subghz_devices_set_frequency(device, f);
            subghz_devices_set_rx(device);
            furi_delay_ms(3);
            float rssi = subghz_devices_get_rssi(device);
            subghz_devices_idle(device);
            furi_string_cat_printf(spec, "%lu %d\n", (unsigned long)f, (int)rssi);
            fox_watchdog_kick();
        }
        File* out = storage_file_alloc(storage);
        if(storage_file_open(out, outpath, FSAM_WRITE, FSOM_CREATE_ALWAYS)) {
            storage_file_write(out, furi_string_get_cstr(spec), furi_string_size(spec));
            storage_file_close(out);
        }
        storage_file_free(out);

        pass++;
        if(passes != 0 && pass >= passes) break;
        if(storage_file_exists(storage, furi_string_get_cstr(stop_path))) break;
        furi_delay_ms(10);
    }

    storage_simply_remove(storage, furi_string_get_cstr(stop_path));
    subghz_devices_idle(device);
    furi_string_free(spec);
    furi_string_free(stop_path);
    furi_record_close(RECORD_STORAGE);
    return true;
}

static void fox_append_out(Storage* storage, uint32_t* written, const char* text, bool reset) {
    File* out = storage_file_alloc(storage);
    bool trunc = reset || (*written > FOX_STREAM_CAP);
    if(storage_file_open(out, FOX_OUT_TXT, FSAM_WRITE, trunc ? FSOM_CREATE_ALWAYS : FSOM_OPEN_APPEND)) {
        if(trunc) *written = 0;
        size_t n = strlen(text);
        if(n) {
            storage_file_write(out, text, n);
            *written += (uint32_t)n;
        }
        storage_file_close(out);
    }
    storage_file_free(out);
}

static void fox_append_block(Storage* storage, uint32_t* written, size_t cnt) {
    File* in = storage_file_alloc(storage);
    if(!storage_file_open(in, FOX_RX_TMP_PATH, FSAM_READ, FSOM_OPEN_EXISTING)) {
        storage_file_free(in);
        return;
    }
    File* out = storage_file_alloc(storage);
    bool trunc = (*written > FOX_STREAM_CAP);
    if(storage_file_open(out, FOX_OUT_TXT, FSAM_WRITE, trunc ? FSOM_CREATE_ALWAYS : FSOM_OPEN_APPEND)) {
        if(trunc) *written = 0;
        char hdr[32];
        int hn = snprintf(hdr, sizeof(hdr), "<FOXRX cnt=%zu>\n", cnt);
        if(hn > 0) {
            storage_file_write(out, hdr, (size_t)hn);
            *written += (uint32_t)hn;
        }
        uint8_t buf[256];
        while(true) {
            uint16_t rd = storage_file_read(in, buf, sizeof(buf));
            if(rd == 0) break;
            storage_file_write(out, buf, rd);
            *written += rd;
            if(rd < sizeof(buf)) break;
        }
        const char* tail = "\n</FOXRX>\n";
        storage_file_write(out, tail, strlen(tail));
        *written += (uint32_t)strlen(tail);
        storage_file_close(out);
    }
    storage_file_free(out);
    storage_file_close(in);
    storage_file_free(in);
}

static bool fox_stream_check_stop(
    Storage* storage, bool* hb_seen, int* hb_miss, uint32_t* last_hb) {
    if(storage_file_exists(storage, FOX_STREAM_STOP)) return true;
    uint32_t now = furi_get_tick();
    if((uint32_t)(now - *last_hb) >= furi_ms_to_ticks(3000)) {
        *last_hb = now;
        if(storage_file_exists(storage, FOX_STREAM_HB)) {
            storage_simply_remove(storage, FOX_STREAM_HB);
            *hb_seen = true;
            *hb_miss = 0;
        } else if(*hb_seen) {
            if(++(*hb_miss) >= 4) return true;
        }
    }
    return false;
}

static bool fox_do_rx_stream(const SubGhzDevice* device, uint32_t freq, int preset_idx, int rssi_dbm) {
    const float rssi_threshold = (float)rssi_dbm;
    const uint32_t window_ms = 2000;

    Storage* storage = furi_record_open(RECORD_STORAGE);
    storage_simply_remove(storage, FOX_STREAM_STOP);
    storage_simply_remove(storage, FOX_STREAM_HB);
    storage_simply_remove(storage, FOX_RX_TMP_PATH);

    uint32_t written = 0;
    fox_append_out(storage, &written, "", true);

    FoxProgress* prog = fox_progress_begin("SubGHz\nListening\nfor captures");
    bool hb_seen = false;
    int hb_miss = 0;
    uint32_t last_hb = furi_get_tick();
    bool stop_req = false;
    bool by_back = false;
    size_t cnt = 0;

    SubGhzRadioPreset preset;
    preset.name = furi_string_alloc_set(fox_preset_name(preset_idx));
    preset.frequency = freq;
    preset.data = NULL;
    preset.data_size = 0;

    subghz_devices_reset(device);
    subghz_devices_idle(device);
    fox_load_preset(device, preset_idx);
    subghz_devices_set_frequency(device, freq);

    while(!stop_req) {
        if(fox_progress_cancelled(prog)) {
            by_back = true;
            break;
        }

        SubGhzEnvironment* env = subghz_environment_alloc();
        void* raw = subghz_protocol_decoder_raw_alloc(env);
        SubGhzWorker* worker = subghz_worker_alloc();
        subghz_worker_set_overrun_callback(
            worker, (SubGhzWorkerOverrunCallback)subghz_protocol_decoder_raw_reset);
        subghz_worker_set_pair_callback(
            worker, (SubGhzWorkerPairCallback)subghz_protocol_decoder_raw_feed);
        subghz_worker_set_context(worker, raw);

        bool had_signal = false;
        if(subghz_protocol_raw_save_to_file_init(
               (SubGhzProtocolDecoderRAW*)raw, FOX_RX_TMP_NAME, &preset)) {
            subghz_devices_idle(device);
            subghz_devices_start_async_rx(device, subghz_worker_rx_callback, worker);
            subghz_worker_start(worker);

            uint32_t wstart = furi_get_tick();
            bool wpaused = false;
            uint8_t tick = 0;
            while((furi_get_tick() - wstart) < furi_ms_to_ticks(window_ms) &&
                  !fox_progress_cancelled(prog) && !stop_req) {
                float rssi = subghz_devices_get_rssi(device);
                bool want_pause = rssi < rssi_threshold;
                if(!want_pause) had_signal = true;
                if(want_pause != wpaused) {
                    subghz_protocol_raw_save_to_file_pause(
                        (SubGhzProtocolDecoderRAW*)raw, want_pause);
                    wpaused = want_pause;
                }
                fox_progress_set(prog, (float)(furi_get_tick() - wstart) / (float)window_ms);
                fox_watchdog_kick();
                if(++tick >= 5) {
                    tick = 0;
                    if(fox_stream_check_stop(storage, &hb_seen, &hb_miss, &last_hb))
                        stop_req = true;
                }
                furi_delay_ms(20);
            }

            subghz_worker_stop(worker);
            subghz_devices_stop_async_rx(device);
            subghz_protocol_raw_save_to_file_stop((SubGhzProtocolDecoderRAW*)raw);
        }

        subghz_worker_free(worker);
        subghz_protocol_decoder_raw_free(raw);
        subghz_environment_free(env);

        if(had_signal) {
            cnt++;
            fox_append_block(storage, &written, cnt);
        }
        storage_simply_remove(storage, FOX_RX_TMP_PATH);
    }

    furi_string_free(preset.name);
    fox_progress_end(prog);
    fox_append_out(
        storage, &written, by_back ? "\n<FOXSTREAMEND reason=back>\n" : "\n<FOXSTREAMEND>\n", false);

    storage_simply_remove(storage, FOX_STREAM_STOP);
    storage_simply_remove(storage, FOX_STREAM_HB);
    storage_simply_remove(storage, FOX_RX_TMP_PATH);
    furi_record_close(RECORD_STORAGE);
    return true;
}

bool fox_subghz_external_present(void) {
    subghz_devices_init();
    const SubGhzDevice* d = radio_device_loader_set(NULL, SubGhzRadioDeviceTypeExternalCC1101);
    bool ext = (d != NULL) && radio_device_loader_is_external(d);
    if(d) radio_device_loader_end(d);
    subghz_devices_deinit();
    return ext;
}

int32_t fox_subghz_channel(const char* args) {
    if(!args || args[0] == '\0') return -1;

    char mode[8] = {0};
    if(sscanf(args, "%7s", mode) != 1) {
        FURI_LOG_E(TAG, "bad args: %s", args);
        return -1;
    }

    subghz_devices_init();
    int32_t rc = 0;

    if(strcmp(mode, "RX") == 0) {
        unsigned long freq = 0, ms = 0;
        int dev = 0, preset = 1;
        int rssi_thr = -65;
        char outpath[256] = {0};
        int n = sscanf(
            args, "%*s %lu %d %lu %255s %d %d", &freq, &dev, &ms, outpath, &preset, &rssi_thr);
        if(n >= 4) {
            if(ms == 0) ms = 4000;
            const SubGhzDevice* device = fox_device_begin(dev);
            if(device) {
                bool ok =
                    fox_do_rx(device, (uint32_t)freq, preset, (uint32_t)ms, outpath, (float)rssi_thr);
                fox_device_end(device);
                rc = ok ? 0 : -2;
            } else {
                rc = -3;
            }
        } else {
            FURI_LOG_E(TAG, "RX parse fail (%d): %s", n, args);
            rc = -1;
        }
    } else if(strcmp(mode, "TX") == 0) {
        unsigned long freq = 0;
        int dev = 0, preset = 1;
        char path[256] = {0};
        int n = sscanf(args, "%*s %255s %lu %d %d", path, &freq, &dev, &preset);
        if(n >= 3) {
            const SubGhzDevice* device = fox_device_begin(dev);
            if(device) {
                rc = fox_do_tx(device, path, (uint32_t)freq, preset);
                fox_device_end(device);
            } else {
                rc = -3;
            }
        } else {
            FURI_LOG_E(TAG, "TX parse fail (%d): %s", n, args);
            rc = -1;
        }
    } else if(strcmp(mode, "SWEEP") == 0) {
        unsigned long start_hz = 0, stop_hz = 0, step_hz = 0;
        int dev = 0, passes = 1;
        char outpath[256] = {0};
        int n = sscanf(
            args, "%*s %lu %lu %lu %d %255s %d", &start_hz, &stop_hz, &step_hz, &dev, outpath,
            &passes);
        if(n >= 5) {
            const SubGhzDevice* device = fox_device_begin(dev);
            if(device) {
                bool ok = fox_do_sweep(
                    device, (uint32_t)start_hz, (uint32_t)stop_hz, (uint32_t)step_hz, outpath,
                    passes);
                fox_device_end(device);
                rc = ok ? 0 : -2;
            } else {
                rc = -3;
            }
        } else {
            FURI_LOG_E(TAG, "SWEEP parse fail (%d): %s", n, args);
            rc = -1;
        }
    } else if(strcmp(mode, "RXCONT") == 0) {
        unsigned long freq = 0;
        int dev = 0, preset = 1, rssi_thr = -65;
        int n = sscanf(args, "%*s %lu %d %d %d", &freq, &dev, &preset, &rssi_thr);
        if(n >= 1) {
            const SubGhzDevice* device = fox_device_begin(dev);
            if(device) {
                bool ok = fox_do_rx_stream(device, (uint32_t)freq, preset, rssi_thr);
                fox_device_end(device);
                rc = ok ? 0 : -2;
            } else {
                rc = -3;
            }
        } else {
            FURI_LOG_E(TAG, "RXCONT parse fail (%d): %s", n, args);
            rc = -1;
        }
    } else {
        FURI_LOG_E(TAG, "unknown mode: %s", mode);
        rc = -1;
    }

    subghz_devices_deinit();
    return rc;
}

size_t fox_subghz_protocol_count(void) {
    return subghz_protocol_registry_count(&subghz_protocol_registry);
}
