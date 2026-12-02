/*
 * CuBit Ladybird port
 * Copyright (C) 2026 Jon Andrew
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Replaces Ladybird's Libraries/LibIPC/StartupTransport.cpp on CuBit
 * (compat/overlay/replacements.txt). Upstream takes over a socket its
 * spawner passed in the SOCKET_TAKEOVER environment variable (or a Mach
 * bootstrap port). A CuBit program has no inherited descriptors and no
 * environment: its connection to its launcher is its launch channel, which
 * the launcher opened with launch_program (compat/launch/LadybirdLaunch.h).
 */
#include <LibIPC/StartupTransport.h>
#include <LibIPC/Transport.h>
#include <compat/launch/LadybirdLaunch.h>

namespace IPC {

ErrorOr<NonnullOwnPtr<Transport>> take_over_startup_transport(StringView)
{
    return CuBitPort::take_launch_transport();
}

}
