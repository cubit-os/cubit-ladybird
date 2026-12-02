/*
 * The Hub on Linux (hosted): a local socket pair, the Hub's end passed as
 * SOCKET_TAKEOVER, as UI/Qt/Application.cpp does. Linux only; CuBit
 * launches the Hub through sysmgr instead (HubLaunch.h).
 *
 * Copyright (C) 2026 Jon Andrew
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <LibCore/Environment.h>
#include <LibCore/Process.h>
#include <LibCore/Socket.h>
#include <LibCore/System.h>
#include <sys/socket.h>

#include <unistd.h>

#include "HubLaunch.h"

namespace CuBitBrowser {

// Hosted, the Hub's stderr is the terminal's already.
void report_hub_end() { }

// Hosted, the window's --data option (or XDG's) names it.
Optional<ByteString> default_data_directory() { return {}; }
Optional<ByteString> default_theme_path() { return {}; }
Optional<ByteString> default_start_url() { return {}; }

ErrorOr<NonnullOwnPtr<IPC::Transport>> launch_hub(ByteString const& hub_path, Vector<ByteString> const& arguments)
{
    int socket_fds[2] {};
    TRY(Core::System::socketpair(AF_LOCAL, SOCK_STREAM | SOCK_CLOEXEC, 0, socket_fds));

    // The Hub ends with the UI's process, which it watches by its pid.
    // (On CuBit it ends with its launch channel: HubLaunchCuBit.cpp.)
    auto hub_arguments = arguments;
    hub_arguments.append(ByteString::formatted("--ui-pid={}", getpid()));
    Core::ProcessSpawnOptions spawn_options {
        .name = "Hub"sv,
        .executable = hub_path,
        .arguments = hub_arguments,
    };
    spawn_options.file_actions.append(Core::FileAction::DupFd { .write_fd = socket_fds[1], .fd = socket_fds[1] });
    TRY(Core::Environment::set("SOCKET_TAKEOVER"sv, ByteString::formatted("ipc:{}", socket_fds[1]), Core::Environment::Overwrite::Yes));
    auto process = Core::Process::spawn(spawn_options);
    TRY(Core::Environment::unset("SOCKET_TAKEOVER"sv));
    TRY(Core::System::close(socket_fds[1]));
    if (process.is_error()) {
        TRY(Core::System::close(socket_fds[0]));
        return process.release_error();
    }
    // The Hub ends with its connection; nothing here waits for it.
    (void)process.release_value();

    auto socket = TRY(Core::LocalSocket::adopt_fd(socket_fds[0]));
    TRY(socket->set_blocking(true));
    return make<IPC::Transport>(move(socket));
}

}
