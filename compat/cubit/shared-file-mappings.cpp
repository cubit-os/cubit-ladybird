/*
 * CuBit Ladybird port
 * Copyright (C) 2026 Jon Andrew
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * mmap(MAP_SHARED) of a file that is only read: ICU's data file, which
 * LibUnicode/ICUData.cpp maps once at start. CuBit's libc copies files into
 * private mappings and leaves shared memory to grants, so a read-only
 * shared mapping is asked for as that private copy: the same bytes, except
 * that later writes to the file by someone else are not seen. Anything
 * else passes through unchanged. Linked into Ladybird's CuBit programs only
 * (-Wl,--wrap=mmap), never into CuBit's libc.
 */
#include <sys/mman.h>
#include <sys/types.h>

extern "C" void* __real_mmap(void* address, size_t length, int protection, int flags, int descriptor, off_t offset);
extern "C" void* __wrap_mmap(void* address, size_t length, int protection, int flags, int descriptor, off_t offset);

// compat/cubit/shared-memory.cpp: a mapping of a shared memory token.
extern "C" void* cubit_port_memory_mmap(size_t length, int protection, int flags, int fd, off_t offset, int* handled);

extern "C" void* __wrap_mmap(void* address, size_t length, int protection, int flags, int descriptor, off_t offset)
{
    if (descriptor >= 0 && (flags & MAP_ANONYMOUS) == 0) {
        int handled = 0;
        void* region = cubit_port_memory_mmap(length, protection, flags, descriptor, offset, &handled);
        if (handled)
            return region;
    }
    bool const shared_file = (flags & MAP_TYPE) == MAP_SHARED && (flags & (MAP_ANONYMOUS | MAP_FIXED)) == 0;
    if (shared_file && (protection & PROT_WRITE) == 0)
        flags = (flags & ~MAP_TYPE) | MAP_PRIVATE;
    return __real_mmap(address, length, protection, flags, descriptor, offset);
}
