#pragma once

#include "protocol_misc_base.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    iButtonProtocolMiscCyfral,
    iButtonProtocolMiscMetakom,
    iButtonProtocolMiscMax,
} iButtonProtocolMisc;

extern const iButtonProtocolMiscBase* const ibutton_protocols_misc[];

extern const ProtocolBase* const ibutton_protocols_misc_dict[];

#ifdef __cplusplus
}
#endif
