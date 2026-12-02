/*
 * CuBit Ladybird port
 * Copyright (C) 2026 Jon Andrew
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * RequestServer's HTTP disk cache is off on CuBit, deliberately:
 * HTTP::DiskCache::create, wrapped at link time in RequestServer only
 * (-Wl,--wrap of its mangled name, compat/CMakeLists.txt; CuBit builds only),
 * creates no cache and says so in one line.
 *
 * Why: the Hub runs a RequestServer per site, and upstream gives all of them
 * the same cache (one SQLite database and its entry files under the
 * profile's cache/), relying on file locks between processes. CuBit's libc
 * locks only within a process (fcntl's record locks), and filesystem.svc
 * has no byte-range locks yet (FS-036), so two RequestServers could corrupt
 * the shared cache. Without this, the cache failed by accident (no
 * --cache-path reaches a helper: its manifest maps no arguments, so
 * DiskCache::create was handed "" and its mkdir was refused).
 *
 * When FS-036 lands: upstream's shared cache with real cross-process locks
 * (not a cache per site); this file goes.
 */
#include <AK/Format.h>
#include <AK/LexicalPath.h>
#include <LibHTTP/Cache/DiskCache.h>

#define CUBIT_DISK_CACHE_CREATE_SYMBOL "_ZN4HTTP9DiskCache6createENS0_4ModeERKN2AK11LexicalPathE"

ErrorOr<Optional<HTTP::DiskCache>> cubit_disk_cache_create(HTTP::DiskCache::Mode, LexicalPath const&)
    __asm__("__wrap_" CUBIT_DISK_CACHE_CREATE_SYMBOL);
// Upstream's function under its real name: referenced, so that a rename or a
// changed signature upstream fails the link instead of passing unnoticed.
ErrorOr<Optional<HTTP::DiskCache>> cubit_disk_cache_create_upstream(HTTP::DiskCache::Mode, LexicalPath const&)
    __asm__("__real_" CUBIT_DISK_CACHE_CREATE_SYMBOL);
[[gnu::used]] static auto* const s_upstream_create = &cubit_disk_cache_create_upstream;

ErrorOr<Optional<HTTP::DiskCache>> cubit_disk_cache_create(HTTP::DiskCache::Mode, LexicalPath const&)
{
    warnln("RequestServer: disk cache off until cross-process file locks (FS-036)");
    return Optional<HTTP::DiskCache> {};
}
