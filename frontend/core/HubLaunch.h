/*
 * Starting Ladybird's Hub and taking the UI's end of its channel. One file
 * per platform implements it: HubLaunchLinux.cpp (hosted: a socket pair, as
 * upstream's Qt UI does) and, on CuBit, the manifest launch through sysmgr
 * with the channel in the startup table (phase b's transport).
 *
 * Copyright (C) 2026 Jon Andrew
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <AK/ByteString.h>
#include <AK/Error.h>
#include <AK/NonnullOwnPtr.h>
#include <AK/Optional.h>
#include <AK/Vector.h>
#include <LibIPC/Transport.h>

namespace CuBitBrowser {

ErrorOr<NonnullOwnPtr<IPC::Transport>> launch_hub(ByteString const& hub_path, Vector<ByteString> const& arguments);

// The Hub went away (its channel closed, or it never answered): report how
// it ended, if it did. On CuBit that also brings out what the Hub wrote to
// its unix.stderr, which the launcher's libc holds until it waits for it.
void report_hub_end();

// Where the window keeps its history and bookmarks when the platform says
// (on CuBit: data/ in the profile its Ladybird_Parameters name).
Optional<ByteString> default_data_directory();
// The platform's page theme when the window names none: on CuBit Ladybird's
// Default.ini in the installation its parameters name (share/Lagom).
Optional<ByteString> default_theme_path();
// The first tab's address the platform names (CuBit: Browser_Parameters'
// start_url), unchecked; none when it names none.
Optional<ByteString> default_start_url();

}
