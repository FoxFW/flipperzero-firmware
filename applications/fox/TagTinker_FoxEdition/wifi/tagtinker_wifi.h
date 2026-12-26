#ifndef TAGTINKER_WIFI_H
#define TAGTINKER_WIFI_H

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

enum {
    TT_PARAM_STRING = 0,
    TT_PARAM_INT    = 1,
    TT_PARAM_ENUM   = 2,
    TT_PARAM_BOOL   = 3,
};

enum {
    TT_ACCENT_NONE   = 0,
    TT_ACCENT_RED    = 1,
    TT_ACCENT_YELLOW = 2,
};

typedef struct TagTinkerWifi TagTinkerWifi;

typedef enum {
    TtWifiEvtOnline,
    TtWifiEvtOffline,
    TtWifiEvtNoBoard,
    TtWifiEvtPlugins,
    TtWifiEvtListFailed,
    TtWifiEvtProgress,
    TtWifiEvtResultBegin,
    TtWifiEvtResultChunk,
    TtWifiEvtResultEnd,
    TtWifiEvtResultAbort,
    TtWifiEvtRunFailed,
} TtWifiEventType;

#define TT_WIFI_MAX_PARAMS  6
#define TT_WIFI_MAX_OPTIONS 8
#define TT_WIFI_MAX_PLUGINS 8

typedef struct {
    char        key[24];
    char        label[24];
    uint8_t     type;
    char        default_value[64];
    uint8_t     option_count;
    char        options[TT_WIFI_MAX_OPTIONS][24];
    int32_t     int_min;
    int32_t     int_max;
} TtWifiParam;

typedef struct {
    char        id[24];
    char        name[40];
    uint8_t     param_count;
    TtWifiParam params[TT_WIFI_MAX_PARAMS];
} TagTinkerWifiPlugin;

typedef struct {
    TtWifiEventType type;
    uint8_t         percent;
    const char*     text;
    uint16_t        width;
    uint16_t        height;
    uint8_t         planes;
    const uint8_t*  data;
    uint16_t        data_len;
} TtWifiEvent;

typedef bool (*TtWifiEventCb)(const TtWifiEvent* e, void* user);

typedef struct { const char* key; const char* value; } TtWifiKV;

bool tagtinker_wifi_has_memory(void);

TagTinkerWifi* tagtinker_wifi_alloc(TtWifiEventCb cb, void* user);
void           tagtinker_wifi_free (TagTinkerWifi* w);

void tagtinker_wifi_check       (TagTinkerWifi* w);
void tagtinker_wifi_list_plugins(TagTinkerWifi* w);
void tagtinker_wifi_cancel      (TagTinkerWifi* w);

uint8_t     tagtinker_wifi_plugin_count(const TagTinkerWifi* w);
const char* tagtinker_wifi_plugin_name (const TagTinkerWifi* w, uint8_t index);
bool        tagtinker_wifi_plugin_load (TagTinkerWifi* w, uint8_t index, TagTinkerWifiPlugin* out);

void tagtinker_wifi_run_plugin(
    TagTinkerWifi* w,
    const char* id,
    uint16_t target_w,
    uint16_t target_h,
    uint8_t accent,
    const TtWifiKV* params, uint8_t n_params);

#endif
