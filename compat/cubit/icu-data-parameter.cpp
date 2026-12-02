/*
 * CuBit Ladybird port
 * Copyright (C) 2026 Jon Andrew
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * getenv, answered from the program's typed launch parameters: CuBit has no
 * environment. The launcher passes a Ladybird_Parameters value (every
 * Ladybird manifest declares the record, manifests/js.ccl), checked by
 * procmgr against the program's signature and read through the libc's
 * cubit_launch_parameters. The names Ladybird asks for, and their answers:
 *   LADYBIRD_ICU_DATA   icu_data (LibUnicode/ICUData.cpp)
 *   HOME                profile ("" for a page process: no profile)
 *   XDG_CONFIG_HOME     profile/config, XDG_DATA_HOME profile/data,
 *   XDG_CACHE_HOME      profile/cache; without a profile (page processes,
 *                       the Compositor), install_root/no-cache: a place in
 *                       the read-only bundle that does not exist, so a cache
 *                       lookup (fontconfig's, LibCore's) finds nothing and a
 *                       cache write is refused, instead of falling back to
 *                       $HOME/.cache, which with HOME "" is /.cache at the
 *                       volume's root
 *   XDG_RUNTIME_DIR     profile/run (none when profile is ""). A STOPGAP:
 *                       a runtime directory should be per-session and not
 *                       persist; a CuBit session-scratch place replaces it
 *                       later. The Hub's profile code creates it.
 *   TZ                  time_zone, or UTC when it is ""
 *   FONTCONFIG_FILE     install_root/fonts/fonts.conf (none when install_root
 *                       is ""): the bundle's own fontconfig configuration,
 *                       naming the bundle's fonts (scripts/stage-headless.sh)
 * A place on the system volume ("@system/...") is answered in its Unix
 * spelling ("/...", which the libc reads as "@system/..."), so that code
 * written for Unix paths (fontconfig's absolute-path test, LexicalPath)
 * takes it as absolute; compat/cubit/self-executable.cpp does the same.
 * Every other name has no value: no getpwuid or /etc fallback is reached
 * for these. Linked into Ladybird's CuBit programs only
 * (-Wl,--wrap=getenv), never into CuBit's libc. The signature's identity
 * comes from the manifest (ladybird-parameters-identity.h, compat/identity.sh).
 */
#include <cubit/parameters.h>
#include <pthread.h>
#include <string.h>

#include "ladybird-parameters-identity.h"

extern "C" char* __wrap_getenv(char const* name);
// The whole Ladybird_Parameters value, for compat/launch (own_parameters):
// its length, or a negative cubit_launch_parameters outcome.
extern "C" long cubit_ladybird_parameters_value(char* value, size_t maximum);
// One string field of this program's value ("" when absent), for the other
// compat objects (compat/cubit/self-executable.cpp: install_root).
extern "C" char const* cubit_ladybird_parameter(char const* field);
// path in its Unix spelling: "@system/x" is "/x" (the libc's reading of a
// leading '/'); any other path as it is. Points into path.
extern "C" char const* cubit_ladybird_unix_spelling(char const* path);

namespace {

constexpr size_t maximum_value_bytes = 1024;

struct Field {
    char const* name;
    char text[maximum_value_bytes + 1];
};

Field fields[] = {
    { "icu_data", {} },
    { "certificate", {} },
    { "install_root", {} },
    { "profile", {} },
    { "time_zone", {} },
    // Browser_Parameters only (the window's): "" for every other program.
    { "start_url", {} },
};

// This program's value: a Ladybird_Parameters one (every Ladybird
// program), else a Browser_Parameters one (the browser window: the same
// fields and its own). Its length, or a negative cubit_launch_parameters
// outcome.
long own_value(char* into, size_t maximum)
{
    long length = cubit_launch_parameters(ladybird_parameters_identity, into, maximum);
    if (length < 0)
        length = cubit_launch_parameters(browser_parameters_identity, into, maximum);
    return length;
}

char home[maximum_value_bytes + 1];
char config_home[maximum_value_bytes + 16];
char data_home[maximum_value_bytes + 16];
char cache_home[maximum_value_bytes + 16];
// A profile-less process's cache: absent, inside the read-only bundle.
constexpr char no_profile_cache_leaf[] = "no-cache";
static_assert(sizeof no_profile_cache_leaf + 1 <= sizeof cache_home - maximum_value_bytes);
char runtime_directory[maximum_value_bytes + 16];
char time_zone[maximum_value_bytes + 1];
// The bundle's fontconfig configuration, under install_root.
constexpr char fontconfig_leaf[] = "fonts/fonts.conf";
char fontconfig_file[maximum_value_bytes + sizeof fontconfig_leaf + 1];
pthread_once_t looked = PTHREAD_ONCE_INIT;

// A string field of the canonical source (name => "text"). CuBit paths and
// zone names hold no quotes or backslashes, so the field ends at the next
// quote.
void field_of(char const* value, char const* name, char* into)
{
    char key[64];
    size_t length = strlen(name);
    if (length + 6 > sizeof key)
        return;
    memcpy(key, name, length);
    memcpy(key + length, " => \"", 6);
    char const* start = strstr(value, key);
    if (!start)
        return;
    start += length + 5;
    char const* end = strchr(start, '"');
    if (!end)
        return;
    size_t size = static_cast<size_t>(end - start);
    if (size > maximum_value_bytes)
        return;
    memcpy(into, start, size);
    into[size] = 0;
}

void under(char* into, char const* base, char const* leaf)
{
    size_t length = strlen(base);
    memcpy(into, base, length);
    into[length] = '/';
    strcpy(into + length + 1, leaf);
}

void look_up_fields()
{
    char value[maximum_value_bytes + 1];
    long length = own_value(value, maximum_value_bytes);
    if (length <= 0)
        return;
    value[length] = 0;
    for (auto& field : fields)
        field_of(value, field.name, field.text);
}

pthread_once_t fields_looked = PTHREAD_ONCE_INIT;

void look_up()
{
    char const* profile = cubit_ladybird_unix_spelling(cubit_ladybird_parameter("profile"));
    strcpy(home, profile);
    if (*profile) {
        under(config_home, profile, "config");
        under(data_home, profile, "data");
        under(cache_home, profile, "cache");
        under(runtime_directory, profile, "run");
    }
    char const* install_root = cubit_ladybird_unix_spelling(cubit_ladybird_parameter("install_root"));
    if (*install_root)
        under(fontconfig_file, install_root, fontconfig_leaf);
    if (!*profile && *install_root)
        under(cache_home, install_root, no_profile_cache_leaf);
    char const* zone = cubit_ladybird_parameter("time_zone");
    strcpy(time_zone, *zone ? zone : "UTC");
}

char* answer(char* text) { return *text ? text : nullptr; }

}

extern "C" char const* cubit_ladybird_unix_spelling(char const* path)
{
    // CuBit.Path_Names.System_Volume, and the separator after it.
    static constexpr char system_volume[] = "@system";
    static constexpr size_t system_volume_length = sizeof system_volume - 1;
    if (strncmp(path, system_volume, system_volume_length) != 0)
        return path;
    if (path[system_volume_length] == '/')
        return path + system_volume_length;
    if (path[system_volume_length] == 0)
        return "/";
    return path;
}

extern "C" char const* cubit_ladybird_parameter(char const* field)
{
    pthread_once(&fields_looked, look_up_fields);
    for (auto& candidate : fields) {
        if (strcmp(candidate.name, field) == 0)
            return candidate.text;
    }
    return "";
}

extern "C" char* __wrap_getenv(char const* name)
{
    if (!name)
        return nullptr;
    pthread_once(&looked, look_up);
    if (strcmp(name, "LADYBIRD_ICU_DATA") == 0)
        return answer(fields[0].text);
    if (strcmp(name, "HOME") == 0)
        return home;   // "" too: a page process has no profile
    if (strcmp(name, "XDG_CONFIG_HOME") == 0)
        return answer(config_home);
    if (strcmp(name, "XDG_DATA_HOME") == 0)
        return answer(data_home);
    if (strcmp(name, "XDG_CACHE_HOME") == 0)
        return answer(cache_home);
    if (strcmp(name, "XDG_RUNTIME_DIR") == 0)
        return answer(runtime_directory);
    if (strcmp(name, "TZ") == 0)
        return time_zone;
    if (strcmp(name, "FONTCONFIG_FILE") == 0)
        return answer(fontconfig_file);
    return nullptr;
}

extern "C" long cubit_ladybird_parameters_value(char* into, size_t maximum)
{
    return own_value(into, maximum);
}
