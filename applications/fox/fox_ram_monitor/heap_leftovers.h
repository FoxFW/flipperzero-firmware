#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define HEAP_LEFTOVER_REGIONS 48

typedef struct {
    uint32_t start;
    uint32_t end;
} HeapRegion;

typedef struct {
    HeapRegion regions[HEAP_LEFTOVER_REGIONS];
    size_t count;
} HeapLeftovers;

typedef void (*HeapLeftoversWrite)(void* context, const char* data, size_t length);

void heap_leftovers_parse_line(HeapLeftovers* leftovers, const char* line, size_t length);

void heap_leftovers_write(const HeapLeftovers* leftovers, HeapLeftoversWrite write, void* context);
