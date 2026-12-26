#include "lfrfid_casi_format.h"

#include <bit_lib/bit_lib.h>

#define CASI_DATA_SIZE           (5)
#define CASI_CREDENTIAL_POSITION (2)
#define CASI_CARD_POSITION       (21)
#define CASI_CARD_FIELD_HIGH     (1UL << (LFRFID_CASI_FIELD_SIZE - 1))

static bool
    lfrfid_casi_format_decode(const uint8_t* card_data, uint32_t* credential, uint32_t* card) {
    uint8_t data[CASI_DATA_SIZE + 1] = {0};
    memcpy(data, card_data, CASI_DATA_SIZE);

    if(bit_lib_get_bits(data, 0, CASI_CREDENTIAL_POSITION) != 0) {
        return false;
    }

    *credential = bit_lib_get_bits_32(data, CASI_CREDENTIAL_POSITION, LFRFID_CASI_FIELD_SIZE);
    if(*credential < LFRFID_CASI_CREDENTIAL_MIN || *credential > LFRFID_CASI_CREDENTIAL_MAX) {
        return false;
    }

    const uint32_t card_field =
        bit_lib_get_bits_32(data, CASI_CARD_POSITION, LFRFID_CASI_FIELD_SIZE);
    *card = card_field >= CASI_CARD_FIELD_HIGH ? card_field - LFRFID_CASI_CARD_OFFSET : card_field;

    return true;
}

void lfrfid_casi_format_encode(uint32_t credential, uint32_t card, uint8_t* data) {
    furi_check(data);
    furi_check(credential >= LFRFID_CASI_CREDENTIAL_MIN);
    furi_check(credential <= LFRFID_CASI_CREDENTIAL_MAX);
    furi_check(card <= LFRFID_CASI_CARD_MAX);

    uint32_t card_field = card;
    if(card >= CASI_CARD_FIELD_HIGH) {
        card_field += LFRFID_CASI_CARD_OFFSET;
    }

    bit_lib_num_to_bytes_be(
        (uint64_t)credential << LFRFID_CASI_FIELD_SIZE | card_field, CASI_DATA_SIZE, data);
}

void lfrfid_casi_format_render(const uint8_t* data, FuriString* result) {
    furi_check(data);
    furi_check(result);

    uint32_t credential;
    uint32_t card;
    if(!lfrfid_casi_format_decode(data, &credential, &card)) {
        return;
    }

    furi_string_cat_printf(result, "\nor C10106: %06lu %06lu", credential, card);
}
