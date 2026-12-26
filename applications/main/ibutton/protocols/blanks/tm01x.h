#pragma once

#include "blank.h"

#ifdef __cplusplus
extern "C" {
#endif

void tm01x_make_image(
    uint8_t rom[IBUTTON_BLANK_ROM_SIZE],
    iButtonBlankKeyType type,
    const uint8_t* data);

#ifdef __cplusplus
}
#endif
