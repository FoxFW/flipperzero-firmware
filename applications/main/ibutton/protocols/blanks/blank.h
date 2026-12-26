#pragma once

#include "../../ibutton_write_targets.h"

#ifdef __cplusplus
extern "C" {
#endif

#define IBUTTON_BLANK_ROM_SIZE 8U

typedef enum {
    iButtonBlankKeyTypeNone,
    iButtonBlankKeyTypeDallas,
    iButtonBlankKeyTypeCyfral,
    iButtonBlankKeyTypeMetakom,

    iButtonBlankKeyTypeMax,
} iButtonBlankKeyType;

typedef enum {
    iButtonBlankWriteFailed,
    iButtonBlankWriteDone,

    iButtonBlankWriteUnfinished,
} iButtonBlankWriteResult;

typedef iButtonBlankWriteResult (*iButtonBlankWriter)(
    OneWireHost* host,
    iButtonBlankKeyType type,
    const uint8_t* data,
    const iButtonWriteTargetContext* write_ctx);

typedef struct {
    const char* name;

    bool enabled_by_default;

    bool (*identify)(OneWireHost* host);

    bool confirm_by_code;

    iButtonBlankWriter write[iButtonBlankKeyTypeMax];
} iButtonBlank;

static inline bool ibutton_blank_write_aborted(const iButtonWriteTargetContext* write_ctx) {
    return write_ctx->abort_cb && write_ctx->abort_cb(write_ctx->context);
}

bool ibutton_blank_write_delay(const iButtonWriteTargetContext* write_ctx, uint32_t ms);

extern const iButtonBlank ibutton_blank_rw1990_1;
extern const iButtonBlank ibutton_blank_rw1990_2;
extern const iButtonBlank ibutton_blank_tm2004;
extern const iButtonBlank ibutton_blank_tm01x;
extern const iButtonBlank ibutton_blank_arctic_bear;
extern const iButtonBlank ibutton_blank_rw057cm;

#ifdef __cplusplus
}
#endif
