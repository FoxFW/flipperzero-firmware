#include "heap_leftovers.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define RAM_START     0x20000008UL
#define LEFTOVER_MAX  256UL
#define LARGE_FREE    1024UL
#define BLOCK_HEADER  8UL
#define BLOCK_USED    0x80000000UL
#define OWNERS_MAX    6
#define WORDS_PER_ROW 8UL

#ifndef HEAP_LEFTOVERS_WORD
#define HEAP_LEFTOVERS_WORD(address) (*(const volatile uint32_t*)(address))
#endif

void heap_leftovers_parse_line(HeapLeftovers* leftovers, const char* line, size_t length) {
    if(length < 23 || leftovers->count >= HEAP_LEFTOVER_REGIONS) return;
    if(memcmp(line, "0x", 2) != 0 || memcmp(line + 10, " - 0x", 5) != 0) return;

    HeapRegion* region = &leftovers->regions[leftovers->count++];
    region->start = strtoul(line, NULL, 16);
    region->end = strtoul(line + 13, NULL, 16);
}

static bool heap_leftovers_is_leftover(const HeapLeftovers* leftovers, size_t index) {
    if(index == 0 || index + 1 >= leftovers->count) return false;

    const HeapRegion* region = &leftovers->regions[index];
    return region->end - region->start <= LEFTOVER_MAX &&
           region->start - leftovers->regions[index - 1].end >= LARGE_FREE &&
           leftovers->regions[index + 1].start - region->end >= LARGE_FREE;
}

static void heap_leftovers_write_block(
    uint32_t block,
    uint32_t size,
    uint32_t static_end,
    HeapLeftoversWrite write,
    void* context) {
    char line[96];
    int length = snprintf(
        line,
        sizeof(line),
        "Block 0x%08lx, %lu bytes. Pointed at from static data:",
        (unsigned long)block,
        (unsigned long)size);
    write(context, line, length);

    uint8_t owners = 0;
    for(uint32_t address = RAM_START; address < static_end && owners < OWNERS_MAX; address += 4) {
        if(HEAP_LEFTOVERS_WORD(address) != block + BLOCK_HEADER) continue;
        length = snprintf(line, sizeof(line), " 0x%08lx", (unsigned long)address);
        write(context, line, length);
        owners++;
    }
    write(context, owners ? "\n" : " nothing\n", owners ? 1 : 9);

    for(uint32_t offset = BLOCK_HEADER; offset < size; offset += 4) {
        length = snprintf(
            line,
            sizeof(line),
            "%08lx%c",
            (unsigned long)HEAP_LEFTOVERS_WORD(block + offset),
            (offset + 4 >= size || (offset / 4) % WORDS_PER_ROW == 1) ? '\n' : ' ');
        write(context, line, length);
    }
}

void heap_leftovers_write(const HeapLeftovers* leftovers, HeapLeftoversWrite write, void* context) {
    static const char title[] = "\n--- Small leftovers between large free blocks ---\n";
    static const char none[] = "None\n";
    write(context, title, sizeof(title) - 1);

    const uint32_t static_end = leftovers->count ? leftovers->regions[0].start : RAM_START;

    bool found = false;
    for(size_t i = 0; i < leftovers->count; i++) {
        if(!heap_leftovers_is_leftover(leftovers, i)) continue;
        found = true;

        uint32_t block = leftovers->regions[i].start;
        while(block < leftovers->regions[i].end) {
            const uint32_t size = HEAP_LEFTOVERS_WORD(block + 4) & ~BLOCK_USED;
            if(size < BLOCK_HEADER || size > leftovers->regions[i].end - block || size % 8) break;
            heap_leftovers_write_block(block, size, static_end, write, context);
            block += size;
        }
    }

    if(!found) write(context, none, sizeof(none) - 1);
}
