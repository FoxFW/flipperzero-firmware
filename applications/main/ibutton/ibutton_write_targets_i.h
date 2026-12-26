#pragma once

#include "ibutton_write_targets.h"

#include "protocols/blanks/blank.h"

#ifdef __cplusplus
extern "C" {
#endif

iButtonWriteTargetMask ibutton_write_targets_for_key_type(iButtonBlankKeyType type);

iButtonWriteTarget ibutton_write_target_by_order(size_t index);

typedef struct {
    iButtonBlankKeyType type;
    const uint8_t* data;
    iButtonWriteTargetMask targets;

    bool (*hears_code)(void* context);
    void* context;
} iButtonWriteTargetRequest;

bool ibutton_write_targets_write(
    OneWireHost* host,
    const iButtonWriteTargetRequest* request,
    const iButtonWriteTargetContext* write_ctx);

#ifdef __cplusplus
}
#endif
