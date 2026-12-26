#pragma once
#include "lfrfid_write_targets.h"

#ifdef __cplusplus
extern "C" {
#endif

LFRFIDWriteTargetMask lfrfid_settings_get_write_targets(void);

bool lfrfid_settings_set_write_targets(LFRFIDWriteTargetMask mask);

#ifdef __cplusplus
}
#endif
