/*
 * CuBit Ladybird port
 * Copyright (C) 2026 Jon Andrew
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Starting a Ladybird program on CuBit and talking to it: the one call the
 * UI uses to start the Hub, and the Hub to start WebContent, RequestServer
 * and ImageDecoder. It replaces upstream's socketpair + Core::Process::spawn
 * + SOCKET_TAKEOVER + IPC::Transport(LocalSocket): no descriptors are
 * inherited and there is no environment.
 *
 * - The program is started through procmgr (sysmgr) by its manifest name.
 *   What it may do (network, files, display, its own launches) is what its
 *   manifest declares and the launcher's own manifest allows it to grant;
 *   WebContent's manifest declares channels only.
 * - Its configuration is its typed Ladybird_Parameters value, checked by
 *   procmgr against the program's signature (manifests/<Program>.ccl). arguments
 *   is the argv after argv[0], and carries only what the program's
 *   manifest maps (RequestServer's --certificate comes from the typed
 *   certificate field, not from here).
 * - A fresh CuBit channel (<cubit/channels.h>: two halves of shared
 *   memory, one per end) joins launcher and child; the launcher's end comes
 *   back as an IPC::Transport (TransportCuBit). The child meets its end
 *   through its launcher endpoint (its manifest's (service "launcher"
 *   "launcher")), which take_launch_transport() does; the launcher's libc
 *   answers that meeting.
 * - The launcher is also the broker of every channel its children hand
 *   each other (TransportHandle), so the child's manifest declares
 *   (Request.Offerable_Self "self-offer") too, and the launcher's own
 *   manifest does as well (a child may declare only what its launcher has).
 *
 * Implemented in compat/launch/LadybirdLaunch.cpp (compiled into LibIPC).
 */
#pragma once

#include <AK/ByteString.h>
#include <AK/Error.h>
#include <AK/NonnullOwnPtr.h>
#include <AK/Optional.h>
#include <AK/Span.h>
#include <AK/Vector.h>
#include <LibIPC/Forward.h>
#include <sys/types.h>

struct cubit_channel;

namespace CuBitPort {

struct PendingLaunch;

// The record every Ladybird program's manifest declares (manifests/<Program>.ccl):
// (type Ladybird_Parameters (record (icu_data String) (certificate String) (install_root String) (profile String) (time_zone String))).
struct LadybirdParameters {
    ByteString icu_data;      // ICU's data file, e.g. "@nvme:0/ladybird/share/icudt78l.dat"
    ByteString certificate;   // RequestServer's CA bundle, or "" for none
    ByteString install_root;  // the staged bundle's read-only place, e.g. "@nvme:0/ladybird"
    ByteString profile;       // the profile's read-write place, or "" for none (page processes)
    ByteString time_zone;     // an IANA name, or "" for UTC
};

// A place the launcher delegates to the child (a subset of its own scopes).
struct DelegatedPlace {
    enum class Access : u8 {
        Read,
        ReadWrite,
    };
    ByteString path;          // a CuBit place, e.g. "@nvme:0/ladybird"
    Access access { Access::Read };
};

// A started program: exit, stop and kill go through its launch handle.
class ChildProcess {
    AK_MAKE_NONCOPYABLE(ChildProcess);

public:
    ChildProcess(ChildProcess&&);
    ChildProcess& operator=(ChildProcess&&);
    ~ChildProcess(); // lets go of the handle; the child keeps running

    // CuBit's process identity, for logs and Ladybird's process list only.
    u64 id() const { return m_id; }
    // The identity folded to a pid_t, as waitpid knows the child.
    pid_t pid() const;

    // Its exit code once it has ended, without blocking.
    Optional<int> exit_code_if_ended();
    // Blocks until it ends; its exit code (128 + n when it was stopped).
    ErrorOr<int> wait_for_exit();
    // Asks it to finish (a Stop control message, as SIGTERM).
    ErrorOr<void> request_stop();
    // Ends it now (as SIGKILL).
    ErrorOr<void> kill();

private:
    friend struct LaunchedProgramAccess;
    ChildProcess() = default;
    u64 m_id { 0 };
    u64 m_handle { 0 };
    u64 m_rights { 0 };
};

struct LaunchedProgram {
    NonnullOwnPtr<IPC::Transport> transport; // the launcher's end of the fresh channel
    ChildProcess process;
};

// Starts program (a name the launcher's manifest may launch, e.g.
// "ladybird-hub.app", "ladybird-webcontent.app") with its typed parameters,
// argv, delegated places and a fresh channel.
ErrorOr<LaunchedProgram> launch_program(
    StringView program,
    LadybirdParameters const& parameters,
    ReadonlySpan<ByteString> arguments = {},
    ReadonlySpan<DelegatedPlace> places = {});

// For the port's spawn seam (compat/webview/Process.cpp): fills a
// Core::Process::spawn launch's parameter value and places
// (compat/launch/CoreLaunch.h).
ErrorOr<void> prepare_launch(PendingLaunch&, LadybirdParameters const&, ReadonlySpan<DelegatedPlace> places = {});

// For the port's spawn seam (compat/webview/Process.cpp): writes the 32-byte
// startup handoff header on a freshly opened launch channel so
// take_launch_transport() either adopts the launch channel directly or imports
// an introduced startup ticket.
ErrorOr<void> send_startup_direct(cubit_channel*);
ErrorOr<void> send_startup_ticket(cubit_channel*, u64 const ticket[3]);

// In a program started by launch_program: its end of the channel its
// launcher made (once; the second call is an error).
ErrorOr<NonnullOwnPtr<IPC::Transport>> take_launch_transport();

// This program's own Ladybird_Parameters (what it passes on to its helpers).
ErrorOr<LadybirdParameters> own_parameters();

}
