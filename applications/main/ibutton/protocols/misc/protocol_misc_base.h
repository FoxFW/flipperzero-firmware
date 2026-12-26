#pragma once

#include <toolbox/protocols/protocol.h>

#include "../protocol_common_i.h"
#include "../blanks/blank.h"

typedef bool (*iButtonProtocolMiscIsValidFunc)(const iButtonProtocolData* data);

typedef void (
    *iButtonProtocolMiscRenderErrorFunc)(FuriString* result, const iButtonProtocolData* data);

typedef struct {
    const ProtocolBase base;

    const iButtonBlankKeyType blank_key_type;

    const iButtonProtocolMiscIsValidFunc is_valid;

    const iButtonProtocolMiscRenderErrorFunc render_error;
} iButtonProtocolMiscBase;
