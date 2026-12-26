#pragma once

#include <furi.h>
#include <toolbox/protocols/protocol_dict.h>
#include "protocols/lfrfid_protocols.h"
#include "lfrfid_hid_format.h"

#ifdef __cplusplus
extern "C" {
#endif

#define LFRFID_MANUAL_FORMAT_FIELDS_MAX (4)

#define LFRFID_MANUAL_FORMAT_HID  (LFRFIDProtocolMax)

#define LFRFID_MANUAL_FORMAT_CASI (LFRFID_MANUAL_FORMAT_HID + LFRFID_HID_FORMAT_COUNT)

typedef struct {
    const char* name;
    uint64_t min;
    uint64_t max;
} LfRfidManualFormatField;

ProtocolId lfrfid_manual_format_protocol(uint32_t format);

void lfrfid_manual_format_get_label(uint32_t format, FuriString* label);

size_t lfrfid_manual_format_fields_count(uint32_t format);

bool lfrfid_manual_format_field(uint32_t format, size_t index, LfRfidManualFormatField* field);

bool lfrfid_manual_format_encode(
    uint32_t format,
    const uint64_t* values,
    size_t values_count,
    uint8_t* data,
    size_t data_size);

void lfrfid_manual_format_render(ProtocolId protocol_id, const uint8_t* data, FuriString* result);

#ifdef __cplusplus
}
#endif
