/*
 * CuBit Ladybird port
 * Copyright (C) 2026 Jon Andrew
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Core::Process::spawn on CuBit (compat/core/Process.cpp, which replaces
 * Ladybird's Libraries/LibCore/Process.cpp): there is no fork or exec; a
 * program is started through procmgr by its manifest name (the executable's
 * last component) with <cubit/channels.h> cubit_launch. Compiled into
 * LibCore, so it knows nothing of LibIPC.
 *
 * A caller that wants the launch channel (compat/webview/Process.cpp, for a
 * helper's IPC) arms a PendingLaunch on its thread first; the next spawn on
 * that thread takes its parameter value and places and leaves the channel
 * there. A spawn with nothing armed passes this program's own
 * Ladybird_Parameters and no places, and closes the channel.
 */
#pragma once

#include <AK/ByteString.h>
#include <AK/Error.h>
#include <AK/Span.h>
#include <AK/Vector.h>
#include <sys/types.h>

struct cubit_channel;

namespace Core {
struct ProcessSpawnOptions;
}

namespace CuBitPort {

struct PendingLaunch {
    ByteString parameters;       // the canonical Ladybird_Parameters value
    Vector<u8> places;           // a CuBit.Launch_Grants region, or empty
    cubit_channel* channel { nullptr };
    u64 identity { 0 };
    u64 handle { 0 };
    u64 rights { 0 };
};

void arm_core_launch(PendingLaunch*);

ErrorOr<pid_t> core_spawn(Core::ProcessSpawnOptions const&, Span<char const*> argv);

}
