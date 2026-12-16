/*
 * CuBit Ladybird port
 * Copyright (C) 2026 Jon Andrew
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Core::File::open_regular_file_or_directory on CuBit, wrapped at link time
 * (-Wl,--wrap of its mangled name, compat/CMakeLists.txt; CuBit builds only).
 *
 * Upstream's FilePosix.cpp opens "/" with O_PATH | O_DIRECTORY and walks each
 * path component with openat() to guard against Linux symlink TOCTOU races.
 * On CuBit, filesystem.svc enforces least-privilege prefix scopes (a helper
 * granted @system/ladybird-profile does not hold read access to "/"), and
 * CuBit's filesystem has no symlinks or O_PATH descriptors. Open the
 * canonical absolute path directly and verify S_ISREG or S_ISDIR via fstat.
 */
#include <AK/LexicalPath.h>
#include <LibCore/File.h>
#include <LibCore/System.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>

#define CUBIT_OPEN_REGULAR_FILE_OR_DIR_SYMBOL "_ZN4Core4File30open_regular_file_or_directoryEN2AK10StringViewE"

ErrorOr<NonnullOwnPtr<Core::File>> cubit_open_regular_file_or_directory(StringView)
    __asm__("__wrap_" CUBIT_OPEN_REGULAR_FILE_OR_DIR_SYMBOL);
ErrorOr<NonnullOwnPtr<Core::File>> cubit_open_regular_file_or_directory_upstream(StringView)
    __asm__("__real_" CUBIT_OPEN_REGULAR_FILE_OR_DIR_SYMBOL);
[[gnu::used]] static auto* const s_upstream_open_regular_file = &cubit_open_regular_file_or_directory_upstream;

ErrorOr<NonnullOwnPtr<Core::File>> cubit_open_regular_file_or_directory(StringView canonical_path)
{
    LexicalPath lexical_path { canonical_path };
    if (!lexical_path.is_absolute())
        return Error::from_errno(EINVAL);

    int fd = TRY(Core::System::open(canonical_path, O_RDONLY | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC));
    auto st_or_error = Core::System::fstat(fd);
    if (st_or_error.is_error()) {
        (void)Core::System::close(fd);
        return st_or_error.release_error();
    }
    auto const st = st_or_error.release_value();
    if (!S_ISREG(st.st_mode) && !S_ISDIR(st.st_mode)) {
        (void)Core::System::close(fd);
        return Error::from_errno(EACCES);
    }
    return Core::File::adopt_fd(fd, Core::File::OpenMode::Read);
}
