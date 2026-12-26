#include "nfc_magic_blank_card.h"

#include <furi_hal_random.h>
#include <nfc/protocols/iso14443_3a/iso14443_3a.h>
#include <nfc/protocols/mf_classic/mf_classic.h>

/* Same card as "Mifare Classic 1k 4byte UID" in the NFC app's Add Manually list */

#define BLANK_CARD_UID_LEN (4)
#define BLANK_CARD_KEY     (0xFFFFFFFFFFFF)

static void nfc_magic_blank_card_sector_trailer(MfClassicData* data, uint8_t block) {
    static const uint8_t access_bits[] = {0xFF, 0x07, 0x80, 0x69};
    MfClassicSectorTrailer* trailer = (MfClassicSectorTrailer*)data->block[block].data;
    const uint8_t sector = mf_classic_get_sector_by_block(block);

    memcpy(trailer->access_bits.data, access_bits, sizeof(access_bits));
    memset(trailer->key_a.data, 0xFF, sizeof(trailer->key_a.data));
    memset(trailer->key_b.data, 0xFF, sizeof(trailer->key_b.data));

    mf_classic_set_key_found(data, sector, MfClassicKeyTypeA, BLANK_CARD_KEY);
    mf_classic_set_key_found(data, sector, MfClassicKeyTypeB, BLANK_CARD_KEY);
}

void nfc_magic_blank_card_mf_classic_1k(NfcDevice* nfc_device) {
    MfClassicData* data = mf_classic_alloc();

    uint8_t uid[BLANK_CARD_UID_LEN] = {0x04};
    furi_hal_random_fill_buf(&uid[1], sizeof(uid) - 1);
    uid[3] |= 0x01;
    mf_classic_set_uid(data, uid, sizeof(uid));

    data->type = MfClassicType1k;
    data->iso14443_3a_data->uid_len = sizeof(uid);
    data->iso14443_3a_data->atqa[0] = 0x04;
    data->iso14443_3a_data->atqa[1] = 0x00;
    data->iso14443_3a_data->sak = 0x08;

    const uint16_t block_num = mf_classic_get_total_block_num(MfClassicType1k);
    for(uint16_t i = 0; i < block_num; i++) {
        if(mf_classic_is_sector_trailer(i)) nfc_magic_blank_card_sector_trailer(data, i);
        mf_classic_set_block_read(data, i, &data->block[i]);
    }

    uint8_t* block_0 = data->block[0].data;
    memset(&block_0[sizeof(uid) + 1], 0xFF, MF_CLASSIC_BLOCK_SIZE - sizeof(uid) - 1);
    block_0[5] = 0x08;
    block_0[6] = 0x04;
    block_0[7] = 0x00;

    nfc_device_set_data(nfc_device, NfcProtocolMfClassic, data);
    mf_classic_free(data);
}
