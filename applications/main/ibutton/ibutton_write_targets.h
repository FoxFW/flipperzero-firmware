#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <one_wire/one_wire_host.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    iButtonWriteTargetRW1990_1,
    iButtonWriteTargetRW1990_2,
    iButtonWriteTargetTM2004,
    iButtonWriteTargetTM01x,
    iButtonWriteTargetArcticBear,
    iButtonWriteTargetRW057CM,

    iButtonWriteTargetMax,
} iButtonWriteTarget;

typedef uint32_t iButtonWriteTargetMask;

#define IBUTTON_WRITE_TARGET_MASK_ALL \
    ((iButtonWriteTargetMask)((1UL << iButtonWriteTargetMax) - 1))

#define IBUTTON_WRITE_TARGET_BIT(target) ((iButtonWriteTargetMask)(1UL << (target)))

iButtonWriteTargetMask ibutton_write_targets_default(void);

const char* ibutton_write_target_name(iButtonWriteTarget target);

typedef struct {
    iButtonWriteTargetMask mask;
    void (*target_cb)(iButtonWriteTarget target, void* context);
    void* context;

    bool (*abort_cb)(void* context);
} iButtonWriteTargetContext;

#ifdef __cplusplus
}
#endif
