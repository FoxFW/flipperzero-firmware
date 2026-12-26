#pragma once

#include "iso14443_3a.h"

#define ISO14443_3A_SAK_CASCADE_BIT (0x04U)
#define ISO14443_3A_SAK_CL1_MASK    (0x64U)

static inline bool iso14443_3a_sak_cl1_is_valid(uint8_t sak_cl1) {
    return (sak_cl1 & (ISO14443_3A_SAK_CASCADE_BIT | ~ISO14443_3A_SAK_CL1_MASK)) ==
           ISO14443_3A_SAK_CASCADE_BIT;
}
