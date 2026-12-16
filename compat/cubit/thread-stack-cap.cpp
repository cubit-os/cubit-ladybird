/*
 * CuBit Ladybird port
 * Copyright (C) 2026 Jon Andrew
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Link-time wrap for pthread_attr_setstacksize() on CuBit (compat/wraps.txt).
 *
 * Upstream Ladybird's LibWeb Rust engine (stage_thread.rs, style_layout_pool.rs)
 * requests 64 MiB stacks per worker thread (Render, Paint, and each Rayon
 * StyleLayout thread = 5 x 64 MiB = 320 MiB per WebContent), relying on Linux
 * demand-paged virtual reservations ("costs address space only").
 *
 * On CuBit, thread stacks are eagerly committed as physical frames up front.
 * Cap huge virtual-only stack requests to 4 MiB so concurrent WebContent
 * processes do not exhaust physical RAM on empty stack pages while still
 * providing ample stack depth (~2,500+ nested DOM/layout frames, 32x musl's
 * 128 KiB default).
 */
#include <pthread.h>
#include <stddef.h>

extern "C" int __real_pthread_attr_setstacksize(pthread_attr_t* attr, size_t stacksize);

extern "C" int __wrap_pthread_attr_setstacksize(pthread_attr_t* attr, size_t stacksize)
{
    constexpr size_t cubit_max_eager_thread_stack = 4 * 1024 * 1024;
    if (stacksize > cubit_max_eager_thread_stack)
        stacksize = cubit_max_eager_thread_stack;
    return __real_pthread_attr_setstacksize(attr, stacksize);
}
