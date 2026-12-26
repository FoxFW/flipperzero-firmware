#pragma once

#include "blank.h"

#ifdef __cplusplus
extern "C" {
#endif

void rw057cm_make_rom(
    uint8_t rom[IBUTTON_BLANK_ROM_SIZE],
    iButtonBlankKeyType type,
    const uint8_t* code);

#ifdef __cplusplus
}
#endif
