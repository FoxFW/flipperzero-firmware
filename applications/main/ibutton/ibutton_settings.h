#pragma once

#include "ibutton_write_targets.h"

#ifdef __cplusplus
extern "C" {
#endif

iButtonWriteTargetMask ibutton_settings_get_write_targets(void);

bool ibutton_settings_set_write_targets(iButtonWriteTargetMask mask);

#ifdef __cplusplus
}
#endif
