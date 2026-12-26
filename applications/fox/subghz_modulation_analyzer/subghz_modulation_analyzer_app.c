#include <furi.h>
#include <furi_hal.h>
#include <gui/gui.h>
#include <gui/view_port.h>
#include <gui/elements.h>
#include <input/input.h>
#include <loader/loader.h>
#include <storage/storage.h>
#include <notification/notification.h>
#include <notification/notification_messages.h>
#include <lib/flipper_format/flipper_format.h>
#include <lib/subghz/subghz_setting.h>
#include "helpers/radio_device_loader.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

extern const uint8_t subghz_device_cc1101_preset_ook_270khz_async_regs[];
extern const uint8_t subghz_device_cc1101_preset_ook_650khz_async_regs[];
extern const uint8_t subghz_device_cc1101_preset_2fsk_dev2_38khz_async_regs[];
extern const uint8_t subghz_device_cc1101_preset_2fsk_dev12khz_async_regs[];
extern const uint8_t subghz_device_cc1101_preset_2fsk_dev47_6khz_async_regs[];
extern const uint8_t subghz_device_cc1101_preset_msk_99_97kb_async_regs[];
extern const uint8_t subghz_device_cc1101_preset_gfsk_9_99kb_async_regs[];

#define MA_MOD_FILTER_COUNT 64u
#define MA_MOD_FILTER_PATH "/ext/subghz/modulation_filter.save"

static uint8_t g_mod_filter[MA_MOD_FILTER_COUNT];
static bool    g_mod_filter_loaded = false;

static void ma_load_mod_filter(void) {
    memset(g_mod_filter, 0x01, sizeof(g_mod_filter));
    Storage* s = furi_record_open(RECORD_STORAGE);
    File*    f = storage_file_alloc(s);
    if(storage_file_open(f, MA_MOD_FILTER_PATH, FSAM_READ, FSOM_OPEN_EXISTING)) {
        storage_file_read(f, g_mod_filter, sizeof(g_mod_filter));
    }
    storage_file_close(f);
    storage_file_free(f);
    furi_record_close(RECORD_STORAGE);
    g_mod_filter_loaded = true;
}

static bool ma_preset_enabled(uint8_t idx) {
    return (!g_mod_filter_loaded) || (idx >= MA_MOD_FILTER_COUNT) || (g_mod_filter[idx] != 0x00);
}
#define RSSI_MIN      (-97.0f)
#define RSSI_MAX      (-60.0f)
#define RSSI_SCALE    2.3f
#define TRIGGER_STEP  1.0f
#define NOISE_MARGIN_DEFAULT 14.0f
#define NOISE_MARGIN_MIN     14.0f
#define NOISE_MARGIN_MAX     30.0f
#define NF_ALPHA             0.15f
#define MAX_HISTORY   4
#define REDRAW_MS     80u

#define ANIM_MS       350u

#define TAG "ModAnalyzer"

#define DWELL_MS        100u
#define SYM_MIN_US       80u
#define SYM_MAX_US     8000u
#define GLITCH_US        60u
#define MIN_CLEAN         8u
#define MIN_LEADER_SCORE  4.0f
#define WIN_RATIO         2.0f
#define WINS_NEEDED       3u
#define RELEASE_MS        300u
#define LISTEN_MS         60u
#define DWELL_RSSI_STEP   10u
#define MA_HIST_BINS     14u
#define MA_MAX_CAND      48u
#define MA_BUILTIN_PRESETS 5u
#define MA_EXTRA_PER_PASS  2u

#define MA_ENV_SAMPLE_US    50u
#define MA_ENV_SAMPLES      800
#define MA_ENV_MISSED       0x7F
#define MA_ENV_MIN_SNR_DB   14
#define MA_ENV_FLOOR_GAP_DB 4
#define MA_ENV_MAX_DROP_DB  10
#define MA_ENV_STRONG_DBM   (-45)
#define MA_ENV_GAP_SAMPLES  60
#define MA_ENV_DIP_SAMPLES  2
#define MA_ENV_AM_DIPS      6
#define MA_ENV_MS_PER_DIP   5u
#define MA_ENV_FM_MS        30u
#define MA_PROBE_MAX_MS     1000u
#define MA_PROBE_QUIET_MS   150u
#define MA_PROBE_WINDOWS    3
#define MA_FLOOR_START_MAX  (-80.0f)

#define LAST_SETTINGS_PATH EXT_PATH("subghz/assets/last_subghz.settings")
#define LAST_SETTINGS_TYPE    "Flipper SubGhz Last Setting File"
#define LAST_SETTINGS_VERSION 3

static inline bool feq(float a, float b) { return fabsf(a-b) < 0.001f; }

typedef enum { ScreenFreqSetup, ScreenScanning } AppScreen;
typedef enum { FeedbackMute=0, FeedbackSound, FeedbackAll, FeedbackVibro, FeedbackCount } FeedbackLevel;

typedef struct {
    volatile uint32_t edges;
    volatile uint32_t clean;
    volatile uint32_t glitch;
    volatile uint16_t hist[MA_HIST_BINS];
} MaDwellStat;

typedef enum {
    MaFamilyUnknown = -1,
    MaFamilyAm = 0,
    MaFamilyFm = 1,
} MaFamily;

typedef struct {
    uint8_t preset_idx;
    float   score;
    float   rssi;
    bool    heard;
    uint8_t wins;
    bool    tried;
} MaCand;

typedef struct {
    Gui*              gui;
    ViewPort*         view_port;
    FuriMessageQueue* input_queue;
    FuriMutex*        mutex;
    NotificationApp*  notifications;
    FuriThread*       scan_thread;

    AppScreen  screen;

    uint8_t    freq_digits[5];
    uint8_t    cursor;

    uint32_t   scan_freq;
    uint8_t    preset_idx;
    float      current_rssi;
    float      rssi_last;
    float      trigger;
    float      noise_floor;
    uint8_t    confidence;

    bool       scan_stop;
    MaDwellStat dwell;
    MaCand     cand[MA_MAX_CAND];
    uint8_t    ncand;
    int8_t     leader_slot;
    bool       signal_present;
    bool       press_active;
    uint8_t    press_leader;
    int8_t     press_family;

    uint8_t    history[MAX_HISTORY];
    uint8_t    history_count[MAX_HISTORY];
    uint8_t    history_len;
    uint8_t    selected_index;
    bool       show_frame;

    FeedbackLevel feedback;
    bool       exit_requested;
    bool       ok_result_selected;
    SubGhzSetting* setting;
    uint8_t    preset_count;
    const SubGhzDevice* radio_device;
} ModAnalApp;

static uint32_t digits_to_hz(const uint8_t* d) {
    uint32_t mhz = (uint32_t)d[0]*100 + d[1]*10 + d[2];
    uint32_t khz = (uint32_t)d[3]*10  + d[4];
    return mhz * 1000000u + khz * 10000u;
}

static void hz_to_digits(uint32_t hz, uint8_t* d) {
    uint32_t mhz = hz / 1000000u;
    uint32_t rem = (hz % 1000000u) / 10000u;
    d[0] = (uint8_t)(mhz / 100 % 10);
    d[1] = (uint8_t)(mhz / 10  % 10);
    d[2] = (uint8_t)(mhz       % 10);
    d[3] = (uint8_t)(rem / 10  % 10);
    d[4] = (uint8_t)(rem       % 10);
}

static void save_freq(ModAnalApp* app) {
    Storage* s = furi_record_open(RECORD_STORAGE);
    FlipperFormat* ff = flipper_format_file_alloc(s);
    if(flipper_format_file_open_existing(ff, LAST_SETTINGS_PATH)) {
        uint32_t freq_hz = digits_to_hz(app->freq_digits);
        if(!flipper_format_update_uint32(ff, "Frequency", &freq_hz, 1)) {
            flipper_format_write_uint32(ff, "Frequency", &freq_hz, 1);
        }
    }
    flipper_format_free(ff);
    furi_record_close(RECORD_STORAGE);
}

static void load_freq(ModAnalApp* app) {
    hz_to_digits(433920000u, app->freq_digits);
    Storage* s = furi_record_open(RECORD_STORAGE);
    FlipperFormat* ff = flipper_format_file_alloc(s);
    if(flipper_format_file_open_existing(ff, LAST_SETTINGS_PATH)) {
        uint32_t version = 0;
        FuriString* type = furi_string_alloc();
        if(flipper_format_read_header(ff, type, &version) &&
           furi_string_equal_str(type, LAST_SETTINGS_TYPE) &&
           version == LAST_SETTINGS_VERSION) {
            uint32_t freq_hz = 0;
            if(flipper_format_read_uint32(ff, "Frequency", &freq_hz, 1) && freq_hz > 0) {
                hz_to_digits(freq_hz, app->freq_digits);
            }
        }
        furi_string_free(type);
    }
    flipper_format_free(ff);
    furi_record_close(RECORD_STORAGE);
}

static void load_trigger(ModAnalApp* app) {
    Storage* s = furi_record_open(RECORD_STORAGE);
    FlipperFormat* ff = flipper_format_file_alloc(s);
    if(flipper_format_file_open_existing(ff, LAST_SETTINGS_PATH)) {
        uint32_t version = 0;
        FuriString* type = furi_string_alloc();
        if(flipper_format_read_header(ff, type, &version) &&
           furi_string_equal_str(type, LAST_SETTINGS_TYPE) &&
           version == LAST_SETTINGS_VERSION) {
            float trigger = NOISE_MARGIN_DEFAULT;
            if(flipper_format_read_float(ff, "FAMargin", &trigger, 1)) {
                if(trigger < NOISE_MARGIN_MIN) trigger = NOISE_MARGIN_MIN;
                if(trigger > NOISE_MARGIN_MAX) trigger = NOISE_MARGIN_MAX;
                app->trigger = trigger;
            }
            flipper_format_rewind(ff);
            uint32_t fb = 0;
            if(flipper_format_read_uint32(ff, "FeedbackLevel", &fb, 1)) {
                app->feedback = (FeedbackLevel)(fb < (uint32_t)FeedbackCount ? fb : 0);
            }
            flipper_format_rewind(ff);
            uint32_t pi = 0;
            if(flipper_format_read_uint32(ff, "FAPresetIndex", &pi, 1)) {
                if(pi < (uint32_t)app->preset_count) app->preset_idx = (uint8_t)pi;
            }
        }
        furi_string_free(type);
    }
    flipper_format_free(ff);
    furi_record_close(RECORD_STORAGE);
}

static void save_trigger(ModAnalApp* app) {
    Storage* s = furi_record_open(RECORD_STORAGE);
    FlipperFormat* ff = flipper_format_file_alloc(s);
    if(flipper_format_file_open_existing(ff, LAST_SETTINGS_PATH)) {
        if(!flipper_format_update_float(ff, "FAMargin", &app->trigger, 1)) {
            flipper_format_write_float(ff, "FAMargin", &app->trigger, 1);
        }
        flipper_format_rewind(ff);
        uint32_t fb = (uint32_t)app->feedback;
        if(!flipper_format_update_uint32(ff, "FeedbackLevel", &fb, 1)) {
            flipper_format_write_uint32(ff, "FeedbackLevel", &fb, 1);
        }
        flipper_format_rewind(ff);
        uint32_t pi = (uint32_t)app->preset_idx;
        if(!flipper_format_update_uint32(ff, "FAPresetIndex", &pi, 1)) {
            flipper_format_write_uint32(ff, "FAPresetIndex", &pi, 1);
        }
    }
    flipper_format_free(ff);
    furi_record_close(RECORD_STORAGE);
}

static void write_result_to_settings(uint32_t freq_hz, uint8_t preset_idx) {
    Storage* s = furi_record_open(RECORD_STORAGE);
    FlipperFormat* ff = flipper_format_file_alloc(s);
    if(flipper_format_file_open_existing(ff, LAST_SETTINGS_PATH)) {
        if(!flipper_format_update_uint32(ff, "Frequency", &freq_hz, 1)) {
            flipper_format_write_uint32(ff, "Frequency", &freq_hz, 1);
        }

        flipper_format_rewind(ff);
        uint32_t preset = preset_idx;
        if(!flipper_format_update_uint32(ff, "Preset", &preset, 1)) {
            flipper_format_write_uint32(ff, "Preset", &preset, 1);
        }
    }
    flipper_format_free(ff);
    furi_record_close(RECORD_STORAGE);
}

static void ma_commit_history(ModAnalApp* app, uint8_t nf) {
    bool in_arr = false;
    for(uint8_t i = 0; i < MAX_HISTORY; i++) {
        if(app->history_count[i] > 0 && app->history[i] == nf) {
            in_arr = true;
            app->history_count[i]++;
            if(i > 0) {
                uint8_t tc = app->history_count[i];
                for(uint8_t j = MAX_HISTORY - 1; j > 0; j--) {
                    uint8_t off = (j >= i) ? 1 : 0;
                    app->history[j] = app->history[j - off];
                    app->history_count[j] = app->history_count[j - off];
                }
                app->history[0] = nf;
                app->history_count[0] = tc;
            }
            break;
        }
    }
    if(!in_arr) {
        app->history[3] = app->history[2];
        app->history[2] = app->history[1];
        app->history[1] = app->history[0];
        app->history[0] = nf;
        app->history_count[3] = app->history_count[2];
        app->history_count[2] = app->history_count[1];
        app->history_count[1] = app->history_count[0];
        app->history_count[0] = 1;
    }
    app->history_len = 0;
    for(uint8_t i = 0; i < MAX_HISTORY; i++)
        if(app->history_count[i] > 0) app->history_len = i + 1;
    app->show_frame = (app->history_len > 0);
}

static void ma_capture_cb(bool level, uint32_t duration, void* ctx) {
    UNUSED(level);
    MaDwellStat* d = ctx;
    d->edges++;
    if(duration < GLITCH_US) {
        d->glitch++;
        return;
    }
    if(duration >= SYM_MIN_US && duration <= SYM_MAX_US) {
        d->clean++;
        uint32_t v = duration / SYM_MIN_US;
        uint32_t b = 0;
        while(v > 1 && b < MA_HIST_BINS - 1) {
            v >>= 1;
            b++;
        }
        d->hist[b]++;
    }
}

static float ma_dwell_score(const MaDwellStat* d) {
    uint32_t clean = d->clean;
    if(clean < MIN_CLEAN) return 0.0f;

    uint32_t top1 = 0, top2 = 0;
    for(uint32_t i = 0; i < MA_HIST_BINS; i++) {
        uint32_t h = d->hist[i];
        if(h >= top1) {
            top2 = top1;
            top1 = h;
        } else if(h > top2) {
            top2 = h;
        }
    }
    float peak = (float)(top1 + top2) / (float)clean;
    float noise = (d->edges > 0) ? (float)d->glitch / (float)d->edges : 1.0f;
    float score = (float)clean * peak * (1.0f - noise);
    return (score > 0.0f) ? score : 0.0f;
}

typedef struct {
    uint32_t active;
    uint32_t dips;
    int      peak_dbm;
    int      depth_db;
} MaEnvelope;

static int ma_env_dbm2(uint8_t raw) {
    return (raw >= 128 ? (int)raw - 256 : (int)raw) - 148;
}

static uint8_t ma_env_raw(float rssi) {
    int v = (int)((rssi + 74.0f) * 2.0f);
    if(v < -128) v = -128;
    if(v > 126) v = 126;
    uint8_t raw = (uint8_t)(v & 0xFF);
    return (raw == MA_ENV_MISSED) ? (uint8_t)(MA_ENV_MISSED - 1) : raw;
}

static void ma_env_measure(const uint8_t* s, int n, float noise_dbm, MaEnvelope* out) {
    int noise = (int)(noise_dbm * 2.0f);
    int peak = -400;
    int second = -400;
    int third = -400;
    int lowest = 400;
    for(int i = 0; i < n; i++) {
        if(s[i] == MA_ENV_MISSED) continue;
        int v = ma_env_dbm2(s[i]);
        if(v < lowest) lowest = v;
        if(v > peak) {
            third = second;
            second = peak;
            peak = v;
        } else if(v > second) {
            third = second;
            second = v;
        } else if(v > third) {
            third = v;
        }
    }
    peak = third;
    if(peak - noise < MA_ENV_MIN_SNR_DB * 2) return;

    int middle = (peak + noise) / 2;
    int32_t sum = 0;
    int32_t count = 0;
    for(int i = 0; i < n; i++) {
        if(s[i] == MA_ENV_MISSED) continue;
        int v = ma_env_dbm2(s[i]);
        if(v > middle) {
            sum += v;
            count++;
        }
    }
    if(count == 0) return;
    int level = (int)(sum / count);
    if(level / 2 > out->peak_dbm) out->peak_dbm = level / 2;
    if((level - lowest) / 2 > out->depth_db) out->depth_db = (level - lowest) / 2;

    int drop = level - noise - MA_ENV_FLOOR_GAP_DB * 2;
    if(drop > MA_ENV_MAX_DROP_DB * 2) drop = MA_ENV_MAX_DROP_DB * 2;
    int low = level - drop;
    int high = low + 4;

    int last_high = -1;
    bool dipped = false;
    for(int i = 0; i < n; i++) {
        if(s[i] == MA_ENV_MISSED) continue;
        int v = ma_env_dbm2(s[i]);
        if(v <= low) {
            dipped = true;
        } else if(v >= high) {
            if(last_high >= 0 && (i - last_high) <= MA_ENV_GAP_SAMPLES) {
                out->active += i - last_high;
                if(dipped && (i - last_high) >= MA_ENV_DIP_SAMPLES) out->dips++;
            }
            last_high = i;
            dipped = false;
        }
    }
}

static int ma_env_decide(const MaEnvelope* e) {
    uint32_t active_ms = e->active * MA_ENV_SAMPLE_US / 1000u;
    if(e->dips >= MA_ENV_AM_DIPS && e->dips * MA_ENV_MS_PER_DIP >= active_ms) return MaFamilyAm;
    if(active_ms < MA_ENV_FM_MS) return -1;
    return (e->dips * MA_ENV_MS_PER_DIP >= active_ms) ? MaFamilyAm : MaFamilyFm;
}

static void ma_env_capture(const SubGhzDevice* device, uint8_t* samples) {
    memset(samples, MA_ENV_MISSED, MA_ENV_SAMPLES);
    uint32_t step = furi_hal_cortex_instructions_per_microsecond() * MA_ENV_SAMPLE_US;
    uint32_t begin = DWT->CYCCNT;
    while(true) {
        uint32_t slot = (DWT->CYCCNT - begin) / step;
        if(slot >= MA_ENV_SAMPLES) break;
        samples[slot] = ma_env_raw(subghz_devices_get_rssi(device));
        while((DWT->CYCCNT - begin) / step == slot) {
        }
    }
}

static void ma_env_listen(const SubGhzDevice* device, uint32_t freq, bool attenuate) {
    static const uint8_t strong_regs[] = {
        0x02, 0x0D, 0x0B, 0x06, 0x08, 0x32, 0x07, 0x04, 0x14, 0x00, 0x13, 0x02, 0x12, 0x04,
        0x11, 0x83, 0x10, 0x67, 0x15, 0x47, 0x18, 0x18, 0x19, 0x16, 0x1D, 0x91, 0x1C, 0x00,
        0x1B, 0x3F, 0x20, 0xFB, 0x22, 0x10, 0x21, 0x56, 0x00, 0x00, 0xC0, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00,
    };
    subghz_devices_idle(device);
    if(attenuate) {
        subghz_devices_load_preset(device, FuriHalSubGhzPresetCustom, (uint8_t*)strong_regs);
    } else {
        subghz_devices_load_preset(device, FuriHalSubGhzPreset2FSKDev476Async, NULL);
    }
    subghz_devices_set_frequency(device, freq);
    subghz_devices_set_rx(device);
    furi_delay_ms(3);
}

static int ma_probe_family(
    ModAnalApp* app,
    const SubGhzDevice* device,
    uint32_t freq,
    float noise,
    uint8_t* samples,
    float* level,
    uint8_t* confidence) {
    bool attenuated = false;
    MaEnvelope env = {.active = 0, .dips = 0, .peak_dbm = -200, .depth_db = 0};
    int family = MaFamilyUnknown;
    uint32_t windows = 0;
    uint32_t quiet = 0;
    uint32_t begin = furi_get_tick();
    while(!app->scan_stop && app->screen == ScreenScanning &&
          furi_get_tick() - begin < furi_ms_to_ticks(MA_PROBE_MAX_MS)) {
        float rssi = subghz_devices_get_rssi(device);
        if(rssi > *level) *level = rssi;
        if(rssi < noise + (float)MA_ENV_MIN_SNR_DB) {
            if(++quiet >= MA_PROBE_QUIET_MS) break;
            furi_delay_ms(1);
            continue;
        }
        quiet = 0;
        ma_env_capture(device, samples);
        ma_env_measure(samples, MA_ENV_SAMPLES, noise, &env);
        windows++;
        family = ma_env_decide(&env);
        if(family == MaFamilyAm) break;
        if(!attenuated && env.peak_dbm > MA_ENV_STRONG_DBM) {
            attenuated = true;
            ma_env_listen(device, freq, attenuated);
            env = (MaEnvelope){.active = 0, .dips = 0, .peak_dbm = -200, .depth_db = 0};
            windows = 0;
            continue;
        }
        if(family != MaFamilyUnknown && windows >= MA_PROBE_WINDOWS) break;
        furi_delay_ms(1);
    }

    uint32_t active_ms = env.active * MA_ENV_SAMPLE_US / 1000u;
    uint32_t am_pct = active_ms ? env.dips * MA_ENV_MS_PER_DIP * 50u / active_ms : 0;
    if(am_pct > 100u) am_pct = 100u;
    *confidence = (uint8_t)(family == MaFamilyAm ? am_pct : 100u - am_pct);
    FURI_LOG_I(
        TAG,
        "probe %lu: %lu ms of signal, %lu dips, depth %d dB, level %d noise %d, %lu windows%s -> %s",
        (unsigned long)freq,
        (unsigned long)active_ms,
        (unsigned long)env.dips,
        env.depth_db,
        env.peak_dbm,
        (int)noise,
        (unsigned long)windows,
        attenuated ? " (attenuated)" : "",
        family == MaFamilyUnknown ? "need more" : (family == MaFamilyFm ? "FM" : "AM"));
    return family;
}

static bool ma_wait_signal(
    const SubGhzDevice* device,
    float threshold,
    float* level,
    float* ambient) {
    float loudest = -200.0f;
    float quiet = -200.0f;
    bool heard = false;
    for(uint32_t i = 0; i < LISTEN_MS; i++) {
        float rssi = subghz_devices_get_rssi(device);
        if(rssi > loudest) loudest = rssi;
        if(rssi >= threshold) {
            heard = true;
            break;
        }
        if(i % (LISTEN_MS / 4u) == 0 && rssi > quiet) quiet = rssi;
        furi_delay_ms(1);
    }
    *level = loudest;
    *ambient = quiet;
    return heard;
}

static int ma_preset_family(const uint8_t* pdata) {
    if(!pdata) return MaFamilyUnknown;
    for(size_t i = 0; i < 128; i += 2) {
        if(pdata[i] == 0 && pdata[i + 1] == 0) break;
        if(pdata[i] == 0x12) return ((pdata[i + 1] & 0x70) == 0x30) ? MaFamilyAm : MaFamilyFm;
    }
    return MaFamilyFm;
}

static int ma_slot_family(ModAnalApp* app, uint8_t slot) {
    return ma_preset_family(
        subghz_setting_get_preset_data(app->setting, app->cand[slot].preset_idx));
}

static int ma_default_slot(ModAnalApp* app, int family) {
    const char* wanted = (family == MaFamilyAm) ? "AM650" : "FM238";
    int first = -1;
    for(uint8_t i = 0; i < app->ncand; i++) {
        if(ma_slot_family(app, i) != family) continue;
        if(first < 0) first = i;
        const char* name = subghz_setting_get_preset_name(app->setting, app->cand[i].preset_idx);
        if(name && strcmp(name, wanted) == 0) return i;
    }
    return first;
}

static int ma_pick_leader(ModAnalApp* app, int family) {
    int leader = ma_default_slot(app, family);
    if(leader < 0) return leader;

    const MaCand* usual = &app->cand[leader];
    int best = -1;
    for(uint8_t i = 0; i < app->ncand; i++) {
        MaCand* c = &app->cand[i];
        if((int)i == leader || ma_slot_family(app, i) != family) continue;
        if(c->heard && usual->heard) {
            bool better = c->score >= MIN_LEADER_SCORE && c->score > WIN_RATIO * usual->score;
            if(better && c->wins < 2u * WINS_NEEDED) c->wins++;
            if(!better && c->wins > 0) c->wins--;
        }
        if(c->wins < WINS_NEEDED) continue;
        if(best < 0 || c->wins > app->cand[best].wins ||
           (c->wins == app->cand[best].wins && c->score > app->cand[best].score)) {
            best = i;
        }
    }
    return (best >= 0) ? best : leader;
}

static bool ma_dwell_slot(ModAnalApp* app, uint8_t slot, uint32_t freq, float threshold) {
    uint8_t* pdata = subghz_setting_get_preset_data(app->setting, app->cand[slot].preset_idx);
    if(pdata == NULL) return false;

    memset((void*)&app->dwell, 0, sizeof(app->dwell));
    subghz_devices_idle(app->radio_device);
    subghz_devices_load_preset(app->radio_device, FuriHalSubGhzPresetCustom, pdata);
    subghz_devices_set_frequency(app->radio_device, freq);
    subghz_devices_start_async_rx(app->radio_device, ma_capture_cb, (void*)&app->dwell);
    float rssi = -200.0f;
    for(uint32_t ms = 0; ms < DWELL_MS; ms += DWELL_RSSI_STEP) {
        furi_delay_ms(DWELL_RSSI_STEP);
        float now = subghz_devices_get_rssi(app->radio_device);
        if(now > rssi) rssi = now;
    }
    subghz_devices_stop_async_rx(app->radio_device);

    bool heard = rssi >= threshold;
    float score = heard ? ma_dwell_score((const MaDwellStat*)&app->dwell) : 0.0f;

    furi_mutex_acquire(app->mutex, FuriWaitForever);
    app->cand[slot].score = score;
    app->cand[slot].rssi = rssi;
    app->cand[slot].heard = heard;
    if(heard) app->rssi_last = rssi;
    app->current_rssi = rssi;
    furi_mutex_release(app->mutex);
    return heard;
}

static uint8_t ma_plan_pass(ModAnalApp* app, int family, uint8_t* order) {
    uint8_t count = 0;
    int first = ma_default_slot(app, family);
    if(first < 0) return 0;
    order[count++] = (uint8_t)first;

    for(uint8_t i = 0; i < app->ncand; i++) {
        app->cand[i].heard = false;
        if((int)i == first || app->cand[i].preset_idx >= MA_BUILTIN_PRESETS) continue;
        if(ma_slot_family(app, i) == family) order[count++] = i;
    }

    for(uint8_t extra = 0; extra < MA_EXTRA_PER_PASS; extra++) {
        int best = -1;
        for(uint8_t round = 0; round < 2 && best < 0; round++) {
            for(uint8_t i = 0; i < app->ncand; i++) {
                MaCand* c = &app->cand[i];
                if(c->preset_idx < MA_BUILTIN_PRESETS || ma_slot_family(app, i) != family) continue;
                bool planned = false;
                for(uint8_t k = 0; k < count; k++)
                    if(order[k] == i) planned = true;
                if(planned) continue;
                if(c->wins > 0) {
                    if(best < 0 || c->wins > app->cand[best].wins) best = i;
                } else if(!c->tried && best < 0) {
                    best = i;
                }
            }
            if(best >= 0) break;
            for(uint8_t i = 0; i < app->ncand; i++)
                app->cand[i].tried = false;
        }
        if(best < 0) break;
        app->cand[best].tried = true;
        order[count++] = (uint8_t)best;
    }
    return count;
}

static void ma_clear_scores(ModAnalApp* app) {
    for(uint8_t i = 0; i < app->ncand; i++) {
        app->cand[i].tried = false;
        app->cand[i].score = 0.0f;
        app->cand[i].heard = false;
        app->cand[i].wins = 0;
    }
}

static void ma_play_feedback(ModAnalApp* app, FeedbackLevel feedback) {
    if(feedback == FeedbackSound) {
        static const NotificationSequence seq_sound_only = {
            &message_note_c5,
            &message_delay_50,
            &message_sound_off,
            NULL,
        };
        notification_message(app->notifications, &seq_sound_only);
    } else if(feedback == FeedbackAll) {
        notification_message(app->notifications, &sequence_success);
    } else if(feedback == FeedbackVibro) {
        notification_message(app->notifications, &sequence_single_vibro);
    }
}

static int32_t ma_scan_thread(void* ctx) {
    ModAnalApp* app = ctx;
    bool radio_on = false;
    bool listening = false;
    bool floor_known = false;
    uint32_t last_heard = 0;
    uint8_t* samples = malloc(MA_ENV_SAMPLES);

    while(true) {
        furi_mutex_acquire(app->mutex, FuriWaitForever);
        bool stop = app->scan_stop;
        bool scanning = (app->screen == ScreenScanning) && !app->exit_requested;
        uint32_t freq = app->scan_freq;
        uint8_t ncand = app->ncand;
        float trigger = app->trigger;
        float noise = app->noise_floor;
        bool press = app->press_active;
        int family = app->press_family;
        FeedbackLevel feedback = app->feedback;
        furi_mutex_release(app->mutex);

        if(stop) break;

        if(!scanning || ncand == 0 || freq == 0) {
            if(radio_on) subghz_devices_idle(app->radio_device);
            radio_on = false;
            listening = false;
            floor_known = false;
            furi_delay_ms(20);
            continue;
        }
        radio_on = true;

        if(!press) {
            if(!listening) {
                ma_env_listen(app->radio_device, freq, false);
                listening = true;
            }

            float level = -200.0f;
            float ambient = -200.0f;
            float threshold = floor_known ? noise + trigger : 200.0f;
            if(!ma_wait_signal(app->radio_device, threshold, &level, &ambient)) {
                if(!floor_known) {
                    noise = (ambient > MA_FLOOR_START_MAX) ? MA_FLOOR_START_MAX : ambient;
                    floor_known = true;
                } else {
                    noise += (ambient - noise) * NF_ALPHA;
                }
                if(noise < RSSI_MIN) noise = RSSI_MIN;
                furi_mutex_acquire(app->mutex, FuriWaitForever);
                app->noise_floor = noise;
                app->current_rssi = level;
                app->rssi_last = level;
                furi_mutex_release(app->mutex);
                continue;
            }

            uint8_t confidence = 0;
            int found = ma_probe_family(
                app, app->radio_device, freq, noise, samples, &level, &confidence);
            listening = false;

            furi_mutex_acquire(app->mutex, FuriWaitForever);
            int slot = (found == MaFamilyUnknown || app->screen != ScreenScanning) ?
                           -1 :
                           ma_default_slot(app, found);
            app->current_rssi = level;
            app->rssi_last = level;
            if(slot >= 0) {
                ma_clear_scores(app);
                app->press_active = true;
                app->press_family = (int8_t)found;
                app->press_leader = app->cand[slot].preset_idx;
                app->leader_slot = (int8_t)slot;
                app->signal_present = true;
                app->confidence = confidence;
            }
            furi_mutex_release(app->mutex);

            if(slot >= 0) {
                last_heard = furi_get_tick();
                ma_play_feedback(app, feedback);
            }
            continue;
        }

        uint8_t order[MA_BUILTIN_PRESETS + MA_EXTRA_PER_PASS + 1];
        furi_mutex_acquire(app->mutex, FuriWaitForever);
        uint8_t planned = ma_plan_pass(app, family, order);
        furi_mutex_release(app->mutex);
        for(uint8_t i = 0; i < planned; i++) {
            uint8_t slot = order[i];

            furi_mutex_acquire(app->mutex, FuriWaitForever);
            bool abort = app->scan_stop || app->screen != ScreenScanning || app->exit_requested;
            furi_mutex_release(app->mutex);
            if(abort) break;

            if(ma_dwell_slot(app, slot, freq, noise + trigger)) {
                last_heard = furi_get_tick();
            } else if(furi_get_tick() - last_heard >= furi_ms_to_ticks(RELEASE_MS)) {
                break;
            }
        }

        furi_mutex_acquire(app->mutex, FuriWaitForever);
        int leader = ma_pick_leader(app, family);
        if(app->press_active && leader >= 0) {
            app->leader_slot = (int8_t)leader;
            app->press_leader = app->cand[leader].preset_idx;
        }
        if(app->press_active && furi_get_tick() - last_heard >= furi_ms_to_ticks(RELEASE_MS)) {
            ma_commit_history(app, app->press_leader);
            ma_clear_scores(app);
            app->press_active = false;
            app->signal_present = false;
            app->leader_slot = -1;
            app->confidence = 0;
        }
        furi_mutex_release(app->mutex);
    }

    free(samples);
    subghz_devices_idle(app->radio_device);
    return 0;
}

static void draw_feedback_icon(Canvas* canvas, uint8_t x, uint8_t y, FeedbackLevel level) {
    canvas_set_color(canvas, ColorBlack);
    if(level == FeedbackMute) {
        canvas_draw_circle(canvas, x+4, y+3, 3);
        canvas_draw_line(canvas, x+1, y+6, x+7, y+0);
    } else if(level == FeedbackVibro) {
        canvas_draw_dot(canvas, x+0, y+3);
        canvas_draw_line(canvas, x+1, y+2, x+2, y+1);
        canvas_draw_line(canvas, x+3, y+1, x+4, y+2);
        canvas_draw_line(canvas, x+4, y+2, x+5, y+3);
        canvas_draw_line(canvas, x+5, y+3, x+6, y+4);
        canvas_draw_line(canvas, x+6, y+4, x+7, y+5);
        canvas_draw_line(canvas, x+7, y+5, x+8, y+4);
        canvas_draw_dot(canvas, x+9, y+3);
    } else {
        canvas_draw_box(canvas, x+0, y+2, 3, 3);
        canvas_draw_line(canvas, x+3, y+1, x+5, y+0);
        canvas_draw_line(canvas, x+3, y+4, x+5, y+6);
        canvas_draw_line(canvas, x+5, y+0, x+5, y+6);
        canvas_draw_line(canvas, x+4, y+1, x+4, y+5);
        if(level == FeedbackAll) {
            canvas_draw_line(canvas, x+7, y+1, x+8, y+2);
            canvas_draw_line(canvas, x+8, y+2, x+8, y+4);
            canvas_draw_line(canvas, x+8, y+4, x+7, y+5);
        }
    }
}

static void draw_rssi(Canvas* c, float rssi, float rssi_last, float trigger, uint8_t x, uint8_t y) {
    if(!feq(rssi, 0.f)) {
        if(rssi > RSSI_MAX) rssi = RSSI_MAX;
        rssi = (rssi - RSSI_MIN) / RSSI_SCALE;
        uint8_t col = 0;
        for(size_t i = 0; i <= (uint8_t)rssi; i++) {
            if((i+1)%4) { col++; canvas_draw_box(c, x+2*i, (y+4)-col, 2, col); }
        }
    }
    if(!feq(rssi_last, 0.f)) {
        if(rssi_last > RSSI_MAX) rssi_last = RSSI_MAX;
        int mx = (int)((rssi_last-RSSI_MIN)/RSSI_SCALE)*2;
        int mh = (int)((rssi_last-RSSI_MIN)/RSSI_SCALE)+1;
        mh -= (mh/4)+3;
        canvas_draw_line(c, x+mx+1, y-mh, x+mx+1, y+3);
    }
    float tr = (trigger-RSSI_MIN)/RSSI_SCALE;
    uint8_t tx = (uint8_t)((float)x + 2*tr);
    canvas_draw_dot(c, tx, y+4);
    canvas_draw_line(c, tx-1, y+5, tx+1, y+5);
    canvas_draw_line(c, x, y+3, x+(uint8_t)((RSSI_MAX-RSSI_MIN)*2/RSSI_SCALE), y+3);
}

static void draw_freq_setup(Canvas* canvas, ModAnalApp* app) {
    canvas_clear(canvas);
    canvas_set_color(canvas, ColorBlack);

    canvas_set_font(canvas, FontPrimary);
    canvas_draw_str_aligned(canvas, 64, 6, AlignCenter, AlignTop, "Set Frequency");

    const uint8_t digit_w = 13;
    const uint8_t dot_w   = 6;
    const uint8_t start_x = 17;
    const uint8_t digit_y = 40;

    canvas_set_font(canvas, FontBigNumbers);
    uint8_t x = start_x;
    for(uint8_t i = 0; i < 5; i++) {
        if(i == 3) {
            canvas_set_font(canvas, FontPrimary);
            canvas_draw_str(canvas, x, digit_y, ".");
            x += dot_w;
            canvas_set_font(canvas, FontBigNumbers);
        }
        char ch[2] = {'0' + app->freq_digits[i], 0};
        canvas_draw_str(canvas, x, digit_y, ch);
        if(i == app->cursor) {
            canvas_draw_box(canvas, x-1, digit_y+2, digit_w-1, 2);
        }
        x += digit_w;
    }
    canvas_set_font(canvas, FontSecondary);
    canvas_draw_str(canvas, x+2, digit_y-2, "MHz");

    elements_button_center(canvas, "Continue");
}

static void draw_name(Canvas* canvas, uint8_t x, uint8_t y, const char* name, size_t width) {
    if(canvas_string_width(canvas, name) <= width) {
        canvas_draw_str(canvas, x, y, name);
        return;
    }
    FuriString* text = furi_string_alloc_set(name);
    elements_string_fit_width(canvas, text, width);
    canvas_draw_str(canvas, x, y, furi_string_get_cstr(text));
    furi_string_free(text);
}

static void draw_scanning(Canvas* canvas, ModAnalApp* app) {
    canvas_clear(canvas);
    canvas_set_color(canvas, ColorBlack);
    canvas_set_font(canvas, FontSecondary);

    canvas_draw_str(canvas, 17, 7, "Modulation Analyzer");

    draw_feedback_icon(canvas, 117, 0, app->feedback);

    uint8_t disp_idx = app->preset_idx;
    bool    is_inverted = false;

    if(app->signal_present && app->leader_slot >= 0 && app->leader_slot < (int8_t)app->ncand) {
        disp_idx = app->cand[app->leader_slot].preset_idx;
        is_inverted = true;
    } else if(app->ncand > 0) {
        uint32_t at = furi_ms_to_ticks(ANIM_MS);
        if(at == 0) at = 1;
        uint8_t slot = (uint8_t)((furi_get_tick() / at) % app->ncand);
        disp_idx = app->cand[slot].preset_idx;
        is_inverted = false;
    }

    const char* preset_display_name =
        subghz_setting_get_preset_name(app->setting, disp_idx);

    if(is_inverted) {
        canvas_draw_box(canvas, 4, 10, 75, 19);
        canvas_set_color(canvas, ColorWhite);
    } else {
        canvas_set_color(canvas, ColorBlack);
    }

    canvas_set_font(canvas, FontPrimary);
    bool two_rows = app->preset_count > MA_BUILTIN_PRESETS;
    draw_name(canvas, 8, 20, preset_display_name, 69);
    {

        canvas_set_font(canvas, FontSecondary);
        float box_dbm = app->signal_present ? app->rssi_last : app->current_rssi;
        if(!feq(box_dbm, 0.0f)) {
            char db[10];
            snprintf(db, sizeof(db), "%ddB", (int)(box_dbm + (box_dbm < 0.0f ? -0.5f : 0.5f)));
            canvas_draw_str(canvas, two_rows ? 36 : 49, two_rows ? 28 : 20, db);
        }
    }
    canvas_set_color(canvas, ColorBlack);

    canvas_set_font(canvas, FontSecondary);
    char fstr[12];
    uint32_t f = app->scan_freq;
    snprintf(fstr, sizeof(fstr), "%lu.%02lu",
        (unsigned long)(f/1000000u),
        (unsigned long)((f%1000000u)/10000u));
    canvas_draw_str(canvas, 90, 16, fstr);
    canvas_draw_str(canvas, 90, 25, "MHz");

    const uint8_t x1=2, x2=66, y=37;
    uint8_t line = 0;
    bool show_frame = app->show_frame && app->history_len > 0;
    for(uint8_t i = 0; i < MAX_HISTORY; i++) {
        uint8_t cx = (i%2==0) ? x1 : x2;
        uint8_t cy = y + line*11;
        if(i%2 != 0) line++;
        uint8_t hidx = app->history[i];
        const char* name = (app->history_count[i]>0 && hidx < app->preset_count)
            ? subghz_setting_get_preset_name(app->setting, hidx) : "------";
        draw_name(canvas, cx, cy, name, (app->history_count[i] > 1) ? 40 : 60);
        if(app->history_count[i] > 1) {
            char rx[8]; snprintf(rx, sizeof(rx), "x%d", app->history_count[i]);
            canvas_draw_str(canvas, cx+41, cy, rx);
        }
        if(show_frame && i==app->selected_index)
            elements_frame(canvas, cx-2, cy-9, 63, 11);
    }

    if(app->signal_present && app->confidence > 0) {
        char cf[8];
        snprintf(cf, sizeof(cf), "%d%%", app->confidence);
        canvas_draw_str(canvas, 2, 62, cf);
    }
    canvas_draw_str(canvas, 33, 62, "RSSI");
    float rssi = app->signal_present ? app->rssi_last : app->current_rssi;
    draw_rssi(canvas, rssi, app->rssi_last, app->noise_floor + app->trigger, 56, 57);
    elements_button_left(canvas, "T-");
    elements_button_right(canvas, "+T");
}

static void draw_cb(Canvas* canvas, void* ctx) {
    ModAnalApp* app = ctx;
    furi_mutex_acquire(app->mutex, FuriWaitForever);
    if(app->screen == ScreenFreqSetup) {
        draw_freq_setup(canvas, app);
    } else {
        draw_scanning(canvas, app);
    }
    furi_mutex_release(app->mutex);
}

static void input_cb(InputEvent* event, void* ctx) {
    furi_message_queue_put((FuriMessageQueue*)ctx, event, FuriWaitForever);
}

static ModAnalApp* app_alloc(void) {
    ModAnalApp* app = malloc(sizeof(ModAnalApp));
    memset(app, 0, sizeof(*app));
    app->mutex       = furi_mutex_alloc(FuriMutexTypeNormal);
    app->trigger     = NOISE_MARGIN_DEFAULT;
    app->noise_floor = RSSI_MIN;
    app->feedback    = FeedbackMute;
    app->screen      = ScreenFreqSetup;
    app->leader_slot = -1;
    load_freq(app);

    subghz_devices_init();
    app->radio_device = radio_device_loader_set(NULL, SubGhzRadioDeviceTypeExternalCC1101);
    subghz_devices_reset(app->radio_device);
    subghz_devices_idle(app->radio_device);

    app->notifications = furi_record_open(RECORD_NOTIFICATION);
    app->gui         = furi_record_open(RECORD_GUI);
    app->view_port   = view_port_alloc();
    app->input_queue = furi_message_queue_alloc(8, sizeof(InputEvent));

    app->setting = subghz_setting_alloc();
    subghz_setting_load(app->setting, EXT_PATH("subghz/assets/setting_user"));
    app->preset_count = (uint8_t)subghz_setting_get_preset_count(app->setting);
    load_trigger(app);
    ma_load_mod_filter();

    while(g_mod_filter_loaded && g_mod_filter[app->preset_idx] == 0x00
          && app->preset_idx < app->preset_count - 1u)
        app->preset_idx++;

    view_port_draw_callback_set(app->view_port, draw_cb, app);
    view_port_input_callback_set(app->view_port, input_cb, app->input_queue);
    gui_add_view_port(app->gui, app->view_port, GuiLayerFullscreen);
    view_port_update(app->view_port);

    app->scan_thread = furi_thread_alloc_ex("MaScan", 3072, ma_scan_thread, app);
    furi_thread_start(app->scan_thread);

    return app;
}

static void start_scanning(ModAnalApp* app) {
    furi_mutex_acquire(app->mutex, FuriWaitForever);
    app->scan_freq = digits_to_hz(app->freq_digits);

    app->ncand = 0;
    for(uint8_t i = 0; i < app->preset_count && app->ncand < MA_MAX_CAND; i++) {
        if(!ma_preset_enabled(i)) continue;
        app->cand[app->ncand].preset_idx = i;
        app->cand[app->ncand].score = 0.0f;
        app->cand[app->ncand].heard = false;
        app->cand[app->ncand].wins = 0;
        app->cand[app->ncand].rssi = RSSI_MIN;
        app->ncand++;
    }
    if(app->ncand == 0) {
        app->cand[0].preset_idx = 0;
        app->cand[0].score = 0.0f;
        app->cand[0].heard = false;
        app->cand[0].wins = 0;
        app->cand[0].rssi = RSSI_MIN;
        app->ncand = 1;
    }

    app->leader_slot = -1;
    app->signal_present = false;
    app->press_active = false;
    app->press_leader = 0;
    app->current_rssi = 0;
    app->rssi_last = 0;
    app->screen = ScreenScanning;
    furi_mutex_release(app->mutex);
}

static void stop_scanning(ModAnalApp* app) {
    furi_mutex_acquire(app->mutex, FuriWaitForever);
    app->screen = ScreenFreqSetup;
    app->signal_present = false;
    app->leader_slot = -1;
    furi_mutex_release(app->mutex);
}

int32_t subghz_modulation_analyzer_app(void* p) {
    char return_marker[24] = {0};
    bool launched_from_garage_menu = false;
    if(p && ((const char*)p)[0]) {
        const char* arg = (const char*)p;
        if(strncmp(arg, "gmenu:", 6) == 0) {
            launched_from_garage_menu = true;
            arg += 6;
        } else if(strncmp(arg, "core:", 5) == 0) {
            arg += 5;
        }
        strncpy(return_marker, arg, sizeof(return_marker) - 1);
    }

    ModAnalApp* app = app_alloc();

    InputEvent event;
    while(!app->exit_requested) {
        if(furi_message_queue_get(app->input_queue, &event, REDRAW_MS) == FuriStatusOk) {
            if(app->screen == ScreenFreqSetup) {
                if(event.key == InputKeyBack && event.type == InputTypeShort) {
                    app->exit_requested = true;
                } else if(event.key == InputKeyOk && event.type == InputTypeShort) {
                    uint32_t candidate = digits_to_hz(app->freq_digits);
                    if(subghz_devices_is_frequency_valid(app->radio_device, candidate)) {
                        save_freq(app);
                        start_scanning(app);
                    }
                } else if((event.key == InputKeyLeft || event.key == InputKeyRight) &&
                           (event.type == InputTypeShort || event.type == InputTypeRepeat)) {
                    furi_mutex_acquire(app->mutex, FuriWaitForever);
                    if(event.key == InputKeyLeft) {
                        if(app->cursor > 0) app->cursor--;
                    } else {
                        if(app->cursor < 4) app->cursor++;
                    }
                    furi_mutex_release(app->mutex);
                } else if((event.key == InputKeyUp || event.key == InputKeyDown) &&
                           (event.type == InputTypeShort || event.type == InputTypeRepeat)) {
                    furi_mutex_acquire(app->mutex, FuriWaitForever);
                    uint8_t* d = &app->freq_digits[app->cursor];
                    if(event.key == InputKeyUp) {
                        *d = (*d + 1) % 10;
                    } else {
                        *d = (*d == 0) ? 9 : (*d - 1);
                    }
                    furi_mutex_release(app->mutex);
                }
            } else {
                if(event.key == InputKeyBack && event.type == InputTypeShort) {
                    stop_scanning(app);
                } else if(event.key == InputKeyLeft &&
                          (event.type == InputTypePress || event.type == InputTypeRepeat)) {
                    furi_mutex_acquire(app->mutex, FuriWaitForever);
                    app->trigger -= TRIGGER_STEP;
                    if(app->trigger < NOISE_MARGIN_MIN) app->trigger = NOISE_MARGIN_MIN;
                    furi_mutex_release(app->mutex);
                } else if(event.key == InputKeyRight &&
                          (event.type == InputTypePress || event.type == InputTypeRepeat)) {
                    furi_mutex_acquire(app->mutex, FuriWaitForever);
                    app->trigger += TRIGGER_STEP;
                    if(app->trigger > NOISE_MARGIN_MAX) app->trigger = NOISE_MARGIN_MAX;
                    furi_mutex_release(app->mutex);
                } else if(event.key == InputKeyUp && event.type == InputTypePress) {
                    furi_mutex_acquire(app->mutex, FuriWaitForever);
                    app->feedback = (FeedbackLevel)((app->feedback+1) % FeedbackCount);
                    furi_mutex_release(app->mutex);
                } else if(event.key == InputKeyDown &&
                          (event.type == InputTypePress || event.type == InputTypeRepeat)) {
                    furi_mutex_acquire(app->mutex, FuriWaitForever);
                    if(app->history_len > 0) {
                        app->show_frame = true;
                        app->selected_index = (app->selected_index+1) % app->history_len;
                    }
                    furi_mutex_release(app->mutex);
                } else if(event.key == InputKeyOk &&
                          (event.type == InputTypeShort || event.type == InputTypeLong)) {
                    furi_mutex_acquire(app->mutex, FuriWaitForever);
                    uint8_t chosen_preset = 0;
                    uint32_t chosen_freq  = app->scan_freq;
                    if(app->show_frame && !app->signal_present && app->history_len > 0) {
                        chosen_preset = app->history[app->selected_index];
                    } else if(app->signal_present && app->leader_slot >= 0 &&
                              app->leader_slot < (int8_t)app->ncand) {
                        chosen_preset = app->cand[app->leader_slot].preset_idx;
                    }
                    furi_mutex_release(app->mutex);
                    stop_scanning(app);
                    save_trigger(app);
                    write_result_to_settings(chosen_freq, chosen_preset);

                    if(return_marker[0]) {
                        const char* ok_marker =
                            launched_from_garage_menu ? "gmenu:readraw" : "readraw";
                        Storage* s = furi_record_open(RECORD_STORAGE);
                        File* f = storage_file_alloc(s);
                        if(storage_file_open(f, "/ext/apps_data/subghz/.focus_menu", FSAM_WRITE, FSOM_CREATE_ALWAYS)) {
                            storage_file_write(f, ok_marker, strlen(ok_marker));
                        }
                        storage_file_close(f);
                        storage_file_free(f);
                        furi_record_close(RECORD_STORAGE);
                    }
                    app->ok_result_selected = true;
                    app->exit_requested = true;
                }
            }
        }
        view_port_update(app->view_port);
    }

    app->scan_stop = true;
    furi_thread_join(app->scan_thread);
    subghz_devices_idle(app->radio_device);
    subghz_devices_sleep(app->radio_device);
    save_trigger(app);

    if(return_marker[0]) {
        if(!app->ok_result_selected) {
            char marker_buf[32] = {0};
            if(launched_from_garage_menu) {
                strcpy(marker_buf, "gmenu:");
                strlcat(marker_buf, return_marker, sizeof(marker_buf));
            } else {
                strncpy(marker_buf, return_marker, sizeof(marker_buf) - 1);
            }
            Storage* s = furi_record_open(RECORD_STORAGE);
            File* f = storage_file_alloc(s);
            if(storage_file_open(f, "/ext/apps_data/subghz/.focus_menu", FSAM_WRITE, FSOM_CREATE_ALWAYS)) {
                storage_file_write(f, marker_buf, strlen(marker_buf));
            }
            storage_file_close(f);
            storage_file_free(f);
            furi_record_close(RECORD_STORAGE);
        }

        Loader* loader = furi_record_open(RECORD_LOADER);
        loader_enqueue_launch(
            loader,
            "subghz",
            NULL,
            LoaderDeferredLaunchFlagNone);
        furi_record_close(RECORD_LOADER);
    }

    furi_thread_free(app->scan_thread);
    app->scan_thread = NULL;
    gui_remove_view_port(app->gui, app->view_port);
    view_port_free(app->view_port);
    furi_message_queue_free(app->input_queue);
    furi_record_close(RECORD_NOTIFICATION);
    furi_record_close(RECORD_GUI);
    subghz_setting_free(app->setting);
    radio_device_loader_end(app->radio_device);
    subghz_devices_deinit();
    furi_mutex_free(app->mutex);
    free(app);
    return 0;
}
