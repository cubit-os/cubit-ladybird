/*
 * CuBit Ladybird port
 * Copyright (C) 2026 Jon Andrew
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * readlink("/proc/self/exe"): Ladybird's Core::System::current_executable_path
 * on Linux. CuBit has no /proc. A program is named by its manifest name,
 * its argv[0], and installed in the place its typed install_root parameter
 * names, so the answer is install_root/bin/<name>
 * ("@nvme:0/ladybird/bin/ladybird-hub.app"): Ladybird then finds its
 * prefix, install_root, and its resources under install_root/share/Lagom.
 * An install_root on the system volume ("@system/ladybird") is answered in
 * its Unix spelling ("/ladybird/bin/ladybird-hub.app"), which the libc
 * reads as the same place.
 * Without an install_root the answer is the name at the system volume's
 * root. Helpers are launched by name (compat/webview/Process.cpp), not
 * looked for there. Every other readlink is the libc's. Linked into
 * Ladybird's CuBit programs only (-Wl,--wrap=readlink).
 */
#include <errno.h>
#include <string.h>
#include <sys/types.h>

extern "C" char* program_invocation_name;
// compat/cubit/icu-data-parameter.cpp: a field of the typed parameters.
extern "C" char const* cubit_ladybird_parameter(char const* field);
extern "C" char const* cubit_ladybird_unix_spelling(char const* path);
extern "C" ssize_t __real_readlink(char const* path, char* buffer, size_t size);
extern "C" ssize_t __wrap_readlink(char const* path, char* buffer, size_t size);

extern "C" ssize_t __wrap_readlink(char const* path, char* buffer, size_t size)
{
    if (!path || strcmp(path, "/proc/self/exe") != 0)
        return __real_readlink(path, buffer, size);
    char const* name = program_invocation_name;
    if (!name || !*name) {
        errno = ENOENT;
        return -1;
    }
    if (char const* slash = strrchr(name, '/'))
        name = slash + 1;
    // On the system volume, in its Unix spelling ("/ladybird/bin/..."), so
    // that Ladybird's LexicalPath takes it as absolute.
    char const* root = cubit_ladybird_unix_spelling(cubit_ladybird_parameter("install_root"));
    char answer[1024];
    size_t root_length = strlen(root);
    size_t name_length = strlen(name);
    if (root_length + name_length + 6 > sizeof answer) {
        errno = ENAMETOOLONG;
        return -1;
    }
    size_t length = 0;
    if (root_length > 0) {
        memcpy(answer, root, root_length);
        memcpy(answer + root_length, "/bin/", 5);
        length = root_length + 5;
    } else {
        answer[0] = '/';
        length = 1;
    }
    memcpy(answer + length, name, name_length);
    length += name_length;
    if (size == 0) {
        errno = EINVAL;
        return -1;
    }
    // readlink truncates silently and does not terminate.
    size_t written = length < size ? length : size;
    memcpy(buffer, answer, written);
    return static_cast<ssize_t>(written);
}
