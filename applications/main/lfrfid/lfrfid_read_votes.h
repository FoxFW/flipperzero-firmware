#pragma once

#include "protocols/lfrfid_protocols.h"

#define LFRFID_READ_VOTES_MAX (3)

typedef struct {
    uint8_t* data;
    size_t data_size;
    size_t count[LFRFID_READ_VOTES_MAX];
    uint8_t used;
    uint8_t next;
} LFRFIDReadVotes;

static inline uint8_t lfrfid_read_votes_limit(ProtocolId protocol) {
    switch(protocol) {
    case LFRFIDProtocolEM4100:
    case LFRFIDProtocolEM4100_32:
    case LFRFIDProtocolEM4100_16:
        return LFRFID_READ_VOTES_MAX;
    default:
        return 1;
    }
}

static inline void lfrfid_read_votes_reset(LFRFIDReadVotes* votes) {
    votes->used = 0;
    votes->next = 0;
}

static inline size_t lfrfid_read_votes_add(
    LFRFIDReadVotes* votes,
    ProtocolId protocol,
    const uint8_t* data,
    size_t size) {
    for(uint8_t i = 0; i < votes->used; i++) {
        if(memcmp(&votes->data[i * votes->data_size], data, size) == 0) {
            return ++votes->count[i];
        }
    }

    const uint8_t limit = lfrfid_read_votes_limit(protocol);
    uint8_t slot = votes->next;
    if(votes->used < limit) {
        slot = votes->used++;
    } else {
        votes->next = (votes->next + 1) % limit;
    }

    memcpy(&votes->data[slot * votes->data_size], data, size);
    votes->count[slot] = 0;
    return 0;
}
