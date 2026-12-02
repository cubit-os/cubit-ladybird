/*
 * CuBit Ladybird port
 * Copyright (C) 2026 Jon Andrew
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * LibWebView's profile coordination on CuBit: WebView::BrowserProcess::connect,
 * replaced at link time (-Wl,--wrap of its mangled name, compat/CMakeLists.txt;
 * CuBit builds only). Upstream finds a browser already running with the
 * profile through a Unix socket and a PID file in the profile's runtime
 * directory, hands it the URLs and exits, or else listens on that socket
 * itself. CuBit has no Unix sockets, and the Hub ended at start ("socket:
 * Address family not supported by protocol"). Here every Hub is the main
 * process of its profile: its launcher (the window, or a test) started it
 * with that profile and talks to it over its launch channel.
 *
 * Open: a second launch with the same profile runs a second Hub on it
 * rather than joining the first. CuBit-native single-instance coordination
 * (a profile's browser found through procmgr, not a socket) replaces this.
 */
#include <LibWebView/BrowserProcess.h>

using WebView::BrowserProcess;

#define CUBIT_CONNECT_SYMBOL "_ZN7WebView14BrowserProcess7connectERKN2AK6VectorINS1_10ByteStringELm0ELNS1_14FastLastAccessE0EEENS_9NewWindowENS1_10StringViewES9_NS1_8OptionalIiEENSA_INS1_12UnixDateTimeEEE"

// The member function's own ABI: the result slot, then this, then its
// parameters (Itanium C++ ABI, x86-64). External linkage: the linker
// resolves the wrapped reference to it.
ErrorOr<BrowserProcess::ProcessDisposition> cubit_browser_process_connect(BrowserProcess*, Vector<ByteString> const&,
    WebView::NewWindow, StringView, StringView, Optional<pid_t>, Optional<UnixDateTime>)
    __asm__("__wrap_" CUBIT_CONNECT_SYMBOL);
// Upstream's function under its real name: referenced below, so that a
// rename or a changed signature upstream fails the link instead of leaving
// the socket path in place unnoticed.
ErrorOr<BrowserProcess::ProcessDisposition> cubit_browser_process_connect_upstream(BrowserProcess*,
    Vector<ByteString> const&, WebView::NewWindow, StringView, StringView, Optional<pid_t>, Optional<UnixDateTime>)
    __asm__("__real_" CUBIT_CONNECT_SYMBOL);
[[gnu::used]] static auto* const s_upstream_connect = &cubit_browser_process_connect_upstream;

ErrorOr<BrowserProcess::ProcessDisposition> cubit_browser_process_connect(BrowserProcess*,
    Vector<ByteString> const&, WebView::NewWindow, StringView, StringView, Optional<pid_t>, Optional<UnixDateTime>)
{
    return BrowserProcess::ProcessDisposition::ContinueMainProcess;
}
