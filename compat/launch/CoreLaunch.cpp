/*
 * CuBit Ladybird port
 * Copyright (C) 2026 Jon Andrew
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * compat/launch/CoreLaunch.h over <cubit/channels.h>.
 */
#include <AK/StringView.h>
#include <LibCore/Process.h>
#include <compat/launch/CoreLaunch.h>
#include <cubit/channels.h>

// compat/cubit/icu-data-parameter.cpp: this program's own value.
extern "C" long cubit_ladybird_parameters_value(char* value, size_t maximum);

namespace CuBitPort {

static thread_local PendingLaunch* t_pending = nullptr;

// The longest parameter value a launch carries (CuBit.Launching's).
static constexpr size_t MAXIMUM_PARAMETER_BYTES = 1024;

void arm_core_launch(PendingLaunch* pending)
{
    t_pending = pending;
}

ErrorOr<pid_t> core_spawn(Core::ProcessSpawnOptions const& options, Span<char const*> argv)
{
    auto* pending = exchange(t_pending, nullptr);

    // The program's manifest name: the executable's last component.
    auto executable = options.executable.view();
    if (auto slash = executable.find_last('/'); slash.has_value())
        executable = executable.substring_view(*slash + 1);
    if (executable.is_empty())
        return Error::from_errno(ENOENT);
    ByteString program { executable };

    char own[MAXIMUM_PARAMETER_BYTES];
    char const* value = nullptr;
    size_t value_length = 0;
    if (pending) {
        value = pending->parameters.characters();
        value_length = pending->parameters.length();
    } else if (long length = cubit_ladybird_parameters_value(own, sizeof own); length > 0) {
        value = own;
        value_length = static_cast<size_t>(length);
    }

    cubit_child child {};
    cubit_channel* channel = nullptr;
    int error = cubit_launch(program.characters(), const_cast<char* const*>(argv.data()),
        pending && !pending->places.is_empty() ? pending->places.data() : nullptr,
        pending ? pending->places.size() : 0, value, value_length, &child, &channel);
    if (error != 0)
        return Error::from_errno(error);
    if (pending) {
        pending->channel = channel;
        pending->identity = child.identity;
        pending->handle = child.handle;
        pending->rights = child.rights;
    } else {
        cubit_channel_close(channel);
    }
    return cubit_child_pid(&child);
}

}
