#pragma once

#include "blank.h"

#ifdef __cplusplus
extern "C" {
#endif

iButtonBlankWriteResult rw1990_write_v1(
    OneWireHost* host,
    iButtonBlankKeyType type,
    const uint8_t* data,
    const iButtonWriteTargetContext* write_ctx);

bool rw1990_read_rom(OneWireHost* host, uint8_t* rom, size_t size);

#ifdef __cplusplus
}
#endif
