#pragma once

#include <furi.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct LfRfidHidFormat LfRfidHidFormat;

#define LFRFID_HID_FORMAT_COUNT (5)

const LfRfidHidFormat* lfrfid_hid_format_get(size_t index);

const char* lfrfid_hid_format_get_name(const LfRfidHidFormat* format);

bool lfrfid_hid_format_has_facility_code(const LfRfidHidFormat* format);

uint64_t lfrfid_hid_format_get_facility_code_max(const LfRfidHidFormat* format);

uint64_t lfrfid_hid_format_get_card_number_max(const LfRfidHidFormat* format);

void lfrfid_hid_format_encode(
    const LfRfidHidFormat* format,
    uint64_t fc,
    uint64_t cn,
    uint8_t* data);

void lfrfid_hid_format_render(const uint8_t* data, FuriString* result);

#ifdef __cplusplus
}
#endif
