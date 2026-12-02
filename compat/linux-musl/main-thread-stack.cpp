/*
 * CuBit Ladybird port
 * Copyright (C) 2026 Jon Andrew
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The hosted twin only (toolchain/linux-musl.cmake). For the main thread,
 * musl's pthread_getattr_np reports the stack as far as Linux has mapped it
 * so far, where glibc reports the whole RLIMIT_STACK and CuBit's libc the
 * program's whole stack contract. Ladybird's Rust stack bound
 * (AK/Rust/src/stack.rs, which the parser's recursion limit starts from)
 * reads it, so on Linux/musl a script overflows at once ("Maximum call
 * stack size exceeded" at 0:0); its C++ StackInfo already corrects for
 * musl. This reports the main thread's stack as glibc does, so the twin
 * sees the stack CuBit gives: the stack mapping's top (from
 * /proc/self/maps; musl's own top is the auxiliary vector's page, below the
 * environment strings, so a large environment would put the bound past
 * the real limit) and RLIMIT_STACK below it, less a guard page. Linked with
 * -Wl,--wrap=pthread_getattr_np.
 */
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/resource.h>
#include <unistd.h>

extern "C" int __real_pthread_getattr_np(pthread_t thread, pthread_attr_t* attributes);
extern "C" int __wrap_pthread_getattr_np(pthread_t thread, pthread_attr_t* attributes);

extern "C" int __wrap_pthread_getattr_np(pthread_t thread, pthread_attr_t* attributes)
{
    int result = __real_pthread_getattr_np(thread, attributes);
    if (result != 0 || getpid() != gettid() || !pthread_equal(thread, pthread_self()))
        return result;
    void* lowest = nullptr;
    size_t size = 0;
    rlimit limit {};
    if (pthread_attr_getstack(attributes, &lowest, &size) != 0 || getrlimit(RLIMIT_STACK, &limit) != 0)
        return result;
    constexpr rlim_t unlimited_stack_bytes = 8 * 1024 * 1024;
    rlim_t whole = limit.rlim_cur == RLIM_INFINITY ? unlimited_stack_bytes : limit.rlim_cur;
    // Less one page: the guard below the stack, as AK::StackInfo counts it.
    whole -= static_cast<rlim_t>(sysconf(_SC_PAGESIZE));
    // The top of the mapping that holds this frame: the main stack's.
    auto here = reinterpret_cast<uintptr_t>(&limit);
    uintptr_t top = reinterpret_cast<uintptr_t>(lowest) + size;
    if (FILE* maps = fopen("/proc/self/maps", "re")) {
        unsigned long first = 0, last = 0;
        char line[512];
        while (fgets(line, sizeof line, maps)) {
            if (sscanf(line, "%lx-%lx", &first, &last) == 2 && here >= first && here < last) {
                top = last;
                break;
            }
        }
        fclose(maps);
    }
    if (whole > top)
        return result;
    pthread_attr_setstack(attributes, reinterpret_cast<void*>(top - whole), whole);
    return result;
}
