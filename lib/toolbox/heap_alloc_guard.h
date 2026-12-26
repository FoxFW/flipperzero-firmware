#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void heap_alloc_guard_init(void);

void heap_alloc_guard_lock(void);

bool heap_alloc_guard_try_lock(uint32_t timeout_ms);

void heap_alloc_guard_unlock(void);

#ifdef __cplusplus
}
#endif
