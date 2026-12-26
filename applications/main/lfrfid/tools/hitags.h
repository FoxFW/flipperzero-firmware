#pragma once
#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LFRFID_HITAGS_PAGE_SIZE 4
#define LFRFID_HITAGS_UID_SIZE  4

typedef struct {
    uint8_t page4[LFRFID_HITAGS_PAGE_SIZE];
    uint8_t page5[LFRFID_HITAGS_PAGE_SIZE];
} LFRFIDHitagS;

typedef bool (*HitagSAbortCallback)(void* context);

bool hitags_read_uid(uint8_t* uid, HitagSAbortCallback abort, void* context);

void hitags_write(const LFRFIDHitagS* data, const uint8_t* uid);

#ifdef __cplusplus
}
#endif
