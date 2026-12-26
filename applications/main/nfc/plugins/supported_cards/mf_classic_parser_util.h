#pragma once

#include <nfc/protocols/mf_classic/mf_classic.h>
#include <nfc/protocols/mf_classic/mf_classic_poller_sync.h>

static inline bool mf_classic_parser_sector_auth(
    Nfc* nfc,
    uint8_t sector,
    MfClassicKey* key_a,
    MfClassicKey* key_b) {
    const uint8_t block_num = mf_classic_get_first_block_num_of_sector(sector);
    if(mf_classic_poller_sync_auth(nfc, block_num, key_a, MfClassicKeyTypeA, NULL) ==
       MfClassicErrorNone)
        return true;
    return mf_classic_poller_sync_auth(nfc, block_num, key_b, MfClassicKeyTypeB, NULL) ==
           MfClassicErrorNone;
}

static inline bool mf_classic_parser_block_has_data(const MfClassicData* data, uint8_t block_num) {
    if(block_num >= mf_classic_get_total_block_num(data->type)) return false;
    if(mf_classic_is_block_read(data, block_num)) return true;

    for(size_t i = 0; i < MF_CLASSIC_BLOCK_SIZE; i++) {
        if(data->block[block_num].data[i] != 0) return true;
    }
    return false;
}

static inline bool mf_classic_parser_sector_read(const MfClassicData* data, uint8_t sector) {
    if(!mf_classic_is_key_found(data, sector, MfClassicKeyTypeA) ||
       !mf_classic_is_key_found(data, sector, MfClassicKeyTypeB)) {
        return false;
    }

    const uint8_t first = mf_classic_get_first_block_num_of_sector(sector);
    const uint8_t count = mf_classic_get_blocks_num_in_sector(sector);
    for(uint8_t i = 0; i < count; i++) {
        if(!mf_classic_is_block_read(data, first + i)) return false;
    }
    return true;
}
