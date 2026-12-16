/*
 * CuBit Ladybird port
 * Copyright (C) 2026 Jon Andrew
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Link-time wrap for fstatfs() on CuBit (compat/wraps.txt).
 *
 * Ladybird 2026.49+ calls Core::System::fstatfs() in
 * WebView::open_local_file_for_renderer() to reject Linux procfs/sysfs mounts
 * before handing a file descriptor to a renderer, and fontconfig calls
 * fstatfs() on font directories. CuBit's libc does not implement Linux
 * SYS_fstatfs (138), and CuBit has no procfs or sysfs: all files exposed
 * through filesystem.svc live on normal CuBit volumes.
 *
 * Validates the descriptor with fstat() first so invalid fds fail with EBADF,
 * then populates a regular non-procfs/non-sysfs statfs record.
 */
#include <errno.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statfs.h>

extern "C" int __wrap_fstatfs(int fd, struct statfs* buf)
{
    if (!buf) {
        errno = EFAULT;
        return -1;
    }
    struct stat st {};
    if (fstat(fd, &st) != 0)
        return -1;

    memset(buf, 0, sizeof(*buf));
    // EXT2_SUPER_MAGIC: neither PROC_SUPER_MAGIC nor SYSFS_MAGIC.
    buf->f_type = 0xEF53;
    buf->f_bsize = 4096;
    buf->f_frsize = 4096;
    buf->f_namelen = 255;
    return 0;
}
