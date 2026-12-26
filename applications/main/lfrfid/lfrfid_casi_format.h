#pragma once

#include <furi.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LFRFID_CASI_FIELD_SIZE     (19)

#define LFRFID_CASI_CREDENTIAL_MIN (150000)

#define LFRFID_CASI_CREDENTIAL_MAX (159999)

#define LFRFID_CASI_CARD_OFFSET    (66606)

#define LFRFID_CASI_CARD_MAX       ((1UL << LFRFID_CASI_FIELD_SIZE) - 1 - LFRFID_CASI_CARD_OFFSET)

void lfrfid_casi_format_encode(uint32_t credential, uint32_t card, uint8_t* data);

void lfrfid_casi_format_render(const uint8_t* data, FuriString* result);

#ifdef __cplusplus
}
#endif
