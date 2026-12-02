/*
 * CuBit Ladybird port
 * Copyright (C) 2026 Jon Andrew
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * compat/launch/LadybirdLaunch.h over <cubit/channels.h>: cubit_launch
 * starts the program through procmgr with its typed parameters and opens
 * its launch channel; the child takes its end with cubit_channel_launcher.
 * Compiled into LibIPC for CuBit builds (compat/cubit-overlay.cmake).
 */
#include <AK/Atomic.h>
#include <AK/ByteString.h>
#include <AK/StringBuilder.h>
#include <AK/Vector.h>
#include <LibIPC/Transport.h>
#include <compat/launch/CoreLaunch.h>
#include <compat/launch/LadybirdLaunch.h>
#include <cubit/channels.h>
#include <signal.h>

// compat/cubit/icu-data-parameter.cpp: this program's own value.
extern "C" long cubit_ladybird_parameters_value(char* value, size_t maximum);

namespace CuBitPort {

// How long a launched program waits for its launcher to answer the meeting
// of its launch channel (the launcher's libc answers at once; this bounds a
// launcher that has gone).
static constexpr u64 LAUNCH_CHANNEL_DEADLINE_MS = 10'000;

// The longest parameter value a launch carries (CuBit.Launching's).
static constexpr size_t MAXIMUM_PARAMETER_BYTES = 1024;

// CuBit.Launch_Grants: version 1, entry count, then rights, name length
// and name per place.
static constexpr u8 LAUNCH_GRANTS_VERSION = 1;
static constexpr u8 READ_RIGHT = 1;
static constexpr u8 WRITE_RIGHT = 2;
static constexpr u8 CREATE_RIGHT = 8;
static constexpr size_t MAXIMUM_PLACES = 16;
static constexpr size_t MAXIMUM_PLACE_NAME_BYTES = 256;

static Error launch_error(int error) { return Error::from_errno(error); }

struct LaunchedProgramAccess {
    static ChildProcess make(cubit_child const& child)
    {
        ChildProcess process;
        process.m_id = child.identity;
        process.m_handle = child.handle;
        process.m_rights = child.rights;
        return process;
    }
    static cubit_child child_of(ChildProcess const& process)
    {
        return cubit_child { process.m_id, process.m_handle, process.m_rights };
    }
};

ChildProcess::ChildProcess(ChildProcess&& other)
    : m_id(exchange(other.m_id, 0))
    , m_handle(exchange(other.m_handle, 0))
    , m_rights(exchange(other.m_rights, 0))
{
}

ChildProcess& ChildProcess::operator=(ChildProcess&& other)
{
    if (this != &other) {
        m_id = exchange(other.m_id, 0);
        m_handle = exchange(other.m_handle, 0);
        m_rights = exchange(other.m_rights, 0);
    }
    return *this;
}

ChildProcess::~ChildProcess() = default;

pid_t ChildProcess::pid() const
{
    auto child = LaunchedProgramAccess::child_of(*this);
    return cubit_child_pid(&child);
}

// A child that did not exit (killed, faulted, or its main thread ended) has
// no exit code of its own: it is reported as a shell reports one ended by
// SIGKILL, never as 0 (which would read as success).
static constexpr int stopped_exit_code = 128 + SIGKILL;

static int code_of(int state, long code)
{
    return state == CUBIT_CHILD_STOPPED ? stopped_exit_code : static_cast<int>(code);
}

Optional<int> ChildProcess::exit_code_if_ended()
{
    auto child = LaunchedProgramAccess::child_of(*this);
    long code = 0;
    int state = cubit_child_wait(&child, CUBIT_CHANNEL_NOW, &code);
    if (state == CUBIT_CHILD_RUNNING || state < 0 || state > CUBIT_CHILD_STOPPED)
        return {};
    return code_of(state, code);
}

ErrorOr<int> ChildProcess::wait_for_exit()
{
    auto child = LaunchedProgramAccess::child_of(*this);
    long code = 0;
    int state = cubit_child_wait(&child, CUBIT_CHANNEL_FOREVER, &code);
    if (state == CUBIT_CHILD_EXITED || state == CUBIT_CHILD_STOPPED)
        return code_of(state, code);
    return Error::from_errno(state > 0 ? state : ECHILD);
}

ErrorOr<void> ChildProcess::request_stop()
{
    auto child = LaunchedProgramAccess::child_of(*this);
    if (int error = cubit_child_request_stop(&child); error != 0)
        return launch_error(error);
    return {};
}

ErrorOr<void> ChildProcess::kill()
{
    auto child = LaunchedProgramAccess::child_of(*this);
    if (int error = cubit_child_kill(&child); error != 0)
        return launch_error(error);
    return {};
}

// The canonical CCL source of a Ladybird_Parameters value: paths hold no
// quotes or backslashes (CuBit names), so the strings are written as they are.
static ErrorOr<ByteString> canonical_parameters(LadybirdParameters const& parameters)
{
    for (auto const* text : { &parameters.icu_data, &parameters.certificate, &parameters.install_root,
             &parameters.profile, &parameters.time_zone }) {
        if (text->contains('"') || text->contains('\\'))
            return Error::from_string_literal("launch_program: a parameter holds a quote or a backslash");
    }
    auto value = ByteString::formatted(
        "(Ladybird_Parameters icu_data => \"{}\" certificate => \"{}\" install_root => \"{}\" profile => \"{}\" time_zone => \"{}\")",
        parameters.icu_data, parameters.certificate, parameters.install_root, parameters.profile, parameters.time_zone);
    if (value.length() > MAXIMUM_PARAMETER_BYTES)
        return Error::from_errno(E2BIG);
    return value;
}

static ErrorOr<Vector<u8>> places_region(ReadonlySpan<DelegatedPlace> places)
{
    Vector<u8> region;
    if (places.is_empty())
        return region;
    if (places.size() > MAXIMUM_PLACES)
        return Error::from_errno(E2BIG);
    TRY(region.try_append(LAUNCH_GRANTS_VERSION));
    TRY(region.try_append(0));
    TRY(region.try_append(static_cast<u8>(places.size())));
    TRY(region.try_append(0));
    for (auto const& place : places) {
        if (place.path.is_empty() || place.path.length() > MAXIMUM_PLACE_NAME_BYTES || place.path[0] != '@')
            return Error::from_errno(EINVAL);
        u8 rights = place.access == DelegatedPlace::Access::Read ? READ_RIGHT : (READ_RIGHT | WRITE_RIGHT | CREATE_RIGHT);
        TRY(region.try_append(rights));
        TRY(region.try_append(static_cast<u8>(place.path.length() & 0xff)));
        TRY(region.try_append(static_cast<u8>(place.path.length() >> 8)));
        TRY(region.try_append(reinterpret_cast<u8 const*>(place.path.characters()), place.path.length()));
    }
    return region;
}

ErrorOr<LaunchedProgram> launch_program(StringView program, LadybirdParameters const& parameters,
    ReadonlySpan<ByteString> arguments, ReadonlySpan<DelegatedPlace> places)
{
    auto program_name = ByteString { program };
    auto value = TRY(canonical_parameters(parameters));
    auto region = TRY(places_region(places));

    // argv: the program's name, then the arguments its manifest maps.
    Vector<char const*> argv;
    TRY(argv.try_append(program_name.characters()));
    for (auto const& argument : arguments)
        TRY(argv.try_append(argument.characters()));
    TRY(argv.try_append(nullptr));

    cubit_child child {};
    cubit_channel* channel = nullptr;
    int error = cubit_launch(program_name.characters(), const_cast<char* const*>(argv.data()),
        region.is_empty() ? nullptr : region.data(), region.size(),
        value.characters(), value.length(), &child, &channel);
    if (error != 0)
        return launch_error(error);
    auto transport = TRY(IPC::Transport::adopt_channel(channel));
    return LaunchedProgram { move(transport), LaunchedProgramAccess::make(child) };
}

ErrorOr<void> prepare_launch(PendingLaunch& pending, LadybirdParameters const& parameters, ReadonlySpan<DelegatedPlace> places)
{
    pending.parameters = TRY(canonical_parameters(parameters));
    pending.places = TRY(places_region(places));
    return {};
}

static Atomic<bool> s_launch_transport_taken { false };

ErrorOr<NonnullOwnPtr<IPC::Transport>> take_launch_transport()
{
    if (s_launch_transport_taken.exchange(true))
        return Error::from_string_literal("take_launch_transport: the launch channel was taken already");
    cubit_channel* end = nullptr;
    int status = cubit_channel_launcher(&end, cubit_channel_now() + LAUNCH_CHANNEL_DEADLINE_MS);
    if (status == CUBIT_CHANNEL_NO_LAUNCHER)
        return Error::from_string_literal("take_launch_transport: no launcher endpoint (the manifest's (service \"launcher\" \"launcher\"))");
    if (status != 0)
        return Error::from_errno(status == CUBIT_CHANNEL_TIMED_OUT ? ETIMEDOUT : ECONNREFUSED);
    return IPC::Transport::adopt_channel(end);
}

// A string field of the canonical value: name => "text".
static Optional<ByteString> field(StringView value, StringView name)
{
    auto key = ByteString::formatted("{} => \"", name);
    auto start = value.find(key);
    if (!start.has_value())
        return {};
    auto rest = value.substring_view(*start + key.length());
    auto end = rest.find('"');
    if (!end.has_value())
        return {};
    return ByteString { rest.substring_view(0, *end) };
}

ErrorOr<LadybirdParameters> own_parameters()
{
    char value[MAXIMUM_PARAMETER_BYTES];
    long length = cubit_ladybird_parameters_value(value, sizeof value);
    if (length <= 0)
        return Error::from_string_literal("own_parameters: this program was given no Ladybird_Parameters value");
    StringView text { value, static_cast<size_t>(length) };
    LadybirdParameters parameters;
    struct Field {
        StringView name;
        ByteString* into;
    };
    Field const fields[] = {
        { "icu_data"sv, &parameters.icu_data },
        { "certificate"sv, &parameters.certificate },
        { "install_root"sv, &parameters.install_root },
        { "profile"sv, &parameters.profile },
        { "time_zone"sv, &parameters.time_zone },
    };
    for (auto const& wanted : fields) {
        auto value = field(text, wanted.name);
        if (!value.has_value())
            return Error::from_string_literal("own_parameters: a malformed Ladybird_Parameters value");
        *wanted.into = value.release_value();
    }
    return parameters;
}

}
