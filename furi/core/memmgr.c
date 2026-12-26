#include "memmgr.h"
#include <string.h>
#include <furi_hal_memory.h>
#include <FreeRTOS.h>

extern void* pvPortMalloc(size_t xSize);
extern void vPortFree(void* pv);
extern size_t xPortGetFreeHeapSize(void);
extern size_t xPortGetTotalHeapSize(void);
extern size_t xPortGetMinimumEverFreeHeapSize(void);
extern size_t memmgr_heap_get_block_size(const void* pv);

/* Silent RAM Recovery: one-shot "skip the next desktop RAM-defrag" flag.
 * See memmgr.h. RAM-only; no locking needed -- a stale read at worst skips or
 * runs one defrag pass, which is self-correcting on the following app exit. */
static volatile bool memmgr_defrag_suppress_flag = false;

void memmgr_defrag_suppress_once(void) {
    memmgr_defrag_suppress_flag = true;
}

bool memmgr_defrag_suppress_consume(void) {
    bool v = memmgr_defrag_suppress_flag;
    memmgr_defrag_suppress_flag = false;
    return v;
}

void* malloc(size_t size) {
    return pvPortMalloc(size);
}

void free(void* ptr) {
    vPortFree(ptr);
}

void* realloc(void* ptr, size_t size) {
    if(size == 0) {
        vPortFree(ptr);
        return NULL;
    }

    void* p = pvPortMalloc(size);
    if(ptr != NULL) {
        const size_t old_size = memmgr_heap_get_block_size(ptr);
        memcpy(p, ptr, (old_size < size) ? old_size : size);
        vPortFree(ptr);
    }

    return p;
}

void* calloc(size_t count, size_t size) {
    size_t total;
    furi_check(!__builtin_mul_overflow(count, size, &total), "out of memory");
    return pvPortMalloc(total);
}

char* strdup(const char* s) {

    furi_check(((uint32_t)s << 2) != 0);

    size_t siz = strlen(s) + 1;
    char* y = pvPortMalloc(siz);
    memcpy(y, s, siz);

    return y;
}

size_t memmgr_get_free_heap(void) {
    return xPortGetFreeHeapSize();
}

size_t memmgr_get_total_heap(void) {
    return configTOTAL_HEAP_SIZE;
}

size_t memmgr_get_minimum_free_heap(void) {
    return xPortGetMinimumEverFreeHeapSize();
}

void* __wrap__malloc_r(struct _reent* r, size_t size) {
    UNUSED(r);
    return pvPortMalloc(size);
}

void __wrap__free_r(struct _reent* r, void* ptr) {
    UNUSED(r);
    vPortFree(ptr);
}

void* __wrap__calloc_r(struct _reent* r, size_t count, size_t size) {
    UNUSED(r);
    return calloc(count, size);
}

void* __wrap__realloc_r(struct _reent* r, void* ptr, size_t size) {
    UNUSED(r);
    return realloc(ptr, size);
}

void* memmgr_alloc_from_pool(size_t size) {
    void* p = furi_hal_memory_alloc(size);
    if(p == NULL) p = malloc(size);

    return p;
}

size_t memmgr_pool_get_free(void) {
    return furi_hal_memory_get_free();
}

size_t memmgr_pool_get_max_block(void) {
    return furi_hal_memory_max_pool_block();
}

void* aligned_malloc(size_t size, size_t alignment) {
    void* p1;
    void** p2;
    int offset = alignment - 1 + sizeof(void*);
    if((p1 = (void*)malloc(size + offset)) == NULL) {
        return NULL;
    }
    p2 = (void**)(((size_t)(p1) + offset) & ~(alignment - 1));
    p2[-1] = p1;
    return p2;
}

void aligned_free(void* p) {
    if(p) {
        free(((void**)p)[-1]);
    }
}
