/*
 * The Hub on CuBit: a manifest launch with a fresh channel (the port's
 * compat/launch/LadybirdLaunch.h, agent 1's), passing on this program's own
 * Ladybird_Parameters. The window's manifest lists the Hub in may_launch.
 * Nothing here falls back to a Unix socket pair.
 *
 * Copyright (C) 2026 Jon Andrew
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <AK/Format.h>
#include <AK/Optional.h>
#include <AK/Vector.h>
#include <LibIPC/Transport.h>
#include <compat/launch/LadybirdLaunch.h>

#include "HubLaunch.h"

// The port's shim (compat/cubit/icu-data-parameter.cpp): "@system/x" as "/x",
// and one string field of this program's parameters ("" when absent).
extern "C" char const* cubit_ladybird_unix_spelling(char const* path);
extern "C" char const* cubit_ladybird_parameter(char const* field);

namespace CuBitBrowser {

// Ladybird's page theme, within the installation.
static constexpr auto THEME_IN_INSTALLATION = "share/Lagom/themes/Default.ini"sv;

// The Hub's process, kept for as long as the window runs: its handle is
// how the window would stop it, and letting go of it leaves it running.
static Optional<CuBitPort::ChildProcess> s_hub;

// The Hub's end, once its channel has ended (HubLink::die) or the start
// failed: its exit code, asked for once. No thread polls for it: waitpid's
// event drain takes every pending kernel notice of this process, the
// window's input wakes among them (CuBit.Wake_Words), so polling it starves
// the window's own wait. The Hub writes its own stderr (its logstore
// records), so nothing needs bringing out.
void report_hub_end()
{
    if (!s_hub.has_value())
        return;
    if (auto code = s_hub->wait_for_exit(); !code.is_error())
        warnln("cubit-browser: the Hub ended with exit code {}", code.value());
    s_hub.clear();
}

Optional<ByteString> default_data_directory()
{
    auto parameters = CuBitPort::own_parameters();
    if (parameters.is_error() || parameters.value().profile.is_empty())
        return {};
    // In Ladybird's (Unix) spelling, as the shims give it every other path.
    return ByteString::formatted("{}/data", cubit_ladybird_unix_spelling(parameters.value().profile.characters()));
}

Optional<ByteString> default_start_url()
{
    auto text = StringView { cubit_ladybird_parameter("start_url"), strlen(cubit_ladybird_parameter("start_url")) };
    if (text.is_empty())
        return {};
    return ByteString { text };
}

Optional<ByteString> default_theme_path()
{
    auto parameters = CuBitPort::own_parameters();
    if (parameters.is_error() || parameters.value().install_root.is_empty())
        return {};
    // Where Ladybird's resources are (stage-frontend.sh), in Ladybird's
    // (Unix) spelling as every other path.
    return ByteString::formatted("{}/{}", cubit_ladybird_unix_spelling(parameters.value().install_root.characters()), THEME_IN_INSTALLATION);
}

ErrorOr<NonnullOwnPtr<IPC::Transport>> launch_hub(ByteString const& hub_program, Vector<ByteString> const& arguments)
{
    auto parameters = TRY(CuBitPort::own_parameters());
    // The Hub's two places, delegated exactly as its parameters name them
    // (CuBit place names, "@system/ladybird"; the port's shims give
    // Ladybird their Unix spelling): the installation, read-only (ICU's
    // data, resources, fonts, root certificates), and the profile,
    // read-write. The window's manifest holds both (its scopes).
    Vector<CuBitPort::DelegatedPlace> places;
    if (!parameters.install_root.is_empty())
        places.append({ parameters.install_root, CuBitPort::DelegatedPlace::Access::Read });
    if (!parameters.profile.is_empty())
        places.append({ parameters.profile, CuBitPort::DelegatedPlace::Access::ReadWrite });
    auto launched = TRY(CuBitPort::launch_program(hub_program, parameters, arguments.span(), places.span()));
    s_hub = move(launched.process);
    return move(launched.transport);
}

}
