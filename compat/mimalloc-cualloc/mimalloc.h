/*
 * CuBit
 * Copyright (C) 2026 Jon Andrew
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The part of mimalloc's interface Ladybird uses (AK/kmalloc.cpp,
 * LibCore/StatsLog.cpp), over the process's one allocator: the libc's
 * malloc family, which on CuBit is CuAlloc (CuBit.Libc_Memory). Header
 * only, inline forwarding, no allocator logic of its own.
 *
 * Heaps: CuBit has one heap and one owner per process, so every mimalloc
 * heap names it. mi_heap_new() hands out a distinct token (Ladybird tells
 * its scratch heap from the thread's default by identity), and
 * mi_heap_set_default() keeps the calling thread's current token so that it
 * returns the previous one, as mimalloc does. Allocation from any heap is
 * malloc's. Ladybird never deletes a heap, so tokens are never freed.
 * Collection and options are mimalloc tuning, with nothing to do here.
 * mi_process_info() reports zeros: the allocator has no RSS figures to give.
 */
#ifndef CUBIT_MIMALLOC_CUALLOC_H
#define CUBIT_MIMALLOC_CUALLOC_H

#include <malloc.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct mi_heap_s {
    char unused;
} mi_heap_t;

/* The options Ladybird sets (they change nothing here). */
typedef enum mi_option_e {
    mi_option_purge_decommits,
    mi_option_os_tag,
} mi_option_t;

/* The process heap's token (one per process, shared by every heap). */
static inline mi_heap_t* cubit_mi_process_heap(void)
{
    static mi_heap_t heap;
    return &heap;
}

/* The heap the calling thread has made its default (only ever a token). */
static inline mi_heap_t** cubit_mi_thread_default(void)
{
    static __thread mi_heap_t* current;
    return &current;
}

static inline void* mi_malloc(size_t size) { return malloc(size); }
static inline void* mi_calloc(size_t count, size_t size) { return calloc(count, size); }
static inline void* mi_realloc(void* pointer, size_t size) { return realloc(pointer, size); }
static inline void mi_free(void* pointer) { free(pointer); }
static inline size_t mi_usable_size(void const* pointer) { return pointer ? malloc_usable_size((void*)(uintptr_t)pointer) : 0; }

static inline void* mi_malloc_aligned(size_t size, size_t alignment)
{
    void* result = NULL;
    return posix_memalign(&result, alignment < sizeof(void*) ? sizeof(void*) : alignment, size) == 0 ? result : NULL;
}

static inline mi_heap_t* mi_heap_get_default(void)
{
    mi_heap_t* current = *cubit_mi_thread_default();
    return current ? current : cubit_mi_process_heap();
}

static inline mi_heap_t* mi_heap_set_default(mi_heap_t* heap)
{
    mi_heap_t* previous = mi_heap_get_default();
    *cubit_mi_thread_default() = heap;
    return previous;
}

static inline mi_heap_t* mi_heap_new(void)
{
    return (mi_heap_t*)malloc(sizeof(mi_heap_t));
}
static inline void mi_heap_delete(mi_heap_t* heap)
{
    if (!heap || heap == cubit_mi_process_heap())
        return;
    if (*cubit_mi_thread_default() == heap)
        *cubit_mi_thread_default() = NULL;
    free(heap);
}
static inline void* mi_heap_malloc(mi_heap_t* heap, size_t size) { (void)heap; return malloc(size); }
static inline void* mi_heap_zalloc(mi_heap_t* heap, size_t size) { (void)heap; return calloc(1, size); }
static inline void* mi_heap_realloc(mi_heap_t* heap, void* pointer, size_t size) { (void)heap; return realloc(pointer, size); }
static inline void* mi_heap_malloc_aligned(mi_heap_t* heap, size_t size, size_t alignment) { (void)heap; return mi_malloc_aligned(size, alignment); }
static inline void mi_heap_collect(mi_heap_t* heap, bool force) { (void)heap; (void)force; }
static inline void mi_collect(bool force) { (void)force; }
static inline void mi_thread_reseed_heaps(void) { }
static inline void mi_option_set(mi_option_t option, long value) { (void)option; (void)value; }
static inline void mi_option_set_default(mi_option_t option, long value) { (void)option; (void)value; }

static inline void mi_process_info(size_t* elapsed_msecs, size_t* user_msecs, size_t* system_msecs,
    size_t* current_rss, size_t* peak_rss, size_t* current_commit, size_t* peak_commit, size_t* page_faults)
{
    size_t* outputs[] = { elapsed_msecs, user_msecs, system_msecs, current_rss, peak_rss, current_commit, peak_commit, page_faults };
    for (size_t i = 0; i < sizeof(outputs) / sizeof(outputs[0]); ++i) {
        if (outputs[i])
            *outputs[i] = 0;
    }
}

#ifdef __cplusplus
}
#endif

#endif
