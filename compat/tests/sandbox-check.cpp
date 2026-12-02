/*
 * CuBit Ladybird port
 * Copyright (C) 2026 Jon Andrew
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * ladybird-sandbox-check: the CuBit sandbox of Ladybird's helpers
 * (compat/sandbox/SandboxCuBit.cpp) refuses a WebContent that holds more
 * than a WebContent may, and lets one through that holds only its own. With
 * its own Ladybird_Parameters (the bundle read-only, a profile read-write),
 * it launches WebContent three times, as the Hub does (launch_program):
 *   - with an extra read-write place, the profile: it must exit, refused;
 *   - packaged with a test-only manifest that adds the network
 *     (ladybird-webcontent-network.app, manifests/tests/WebContent-network.ccl):
 *     it must exit, refused;
 *   - as the Hub launches it (the bundle, read-only): it must start and
 *     still run when the check stops it.
 * Before the CuBit sandbox, upstream's Linux one ended every WebContent
 * (the third case fails); a sandbox that let everything through would pass
 * the third and fail the first two. Each refusal and the confinement
 * verified are on the console too (CuBit sandbox: ...), which the headless
 * test checks. Verdicts go to the kernel console; the last line is
 * LADYBIRD-SANDBOX-CHECK: PASS or LADYBIRD-SANDBOX-CHECK: FAIL.
 */
#include <AK/ByteString.h>
#include <AK/Time.h>
#include <LibCore/EventLoop.h>
#include <LibCore/System.h>
#include <LibIPC/Transport.h>
#include <LibMain/Main.h>
#include <compat/launch/LadybirdLaunch.h>
#include <cubit/debug.h>
#include <signal.h>

namespace {

int failures = 0;

void say(StringView name, bool ok)
{
    auto line = ByteString::formatted("ladybird-sandbox-check: {} {}\n", name, ok ? "PASS" : "FAIL");
    cubit_debug_write(line.characters(), line.length());
    if (!ok)
        ++failures;
}

// How long a refused WebContent may take to end, and how long one let
// through must keep running (its start-up: ICU, the JS agent; seconds).
constexpr auto refusal_limit = AK::Duration::from_seconds(60);
constexpr auto running_proof = AK::Duration::from_seconds(20);
constexpr auto poll_interval = AK::Duration::from_milliseconds(50);
// What compat/launch reports for a child that was stopped, not exited.
constexpr int stopped_exit_code = 128 + SIGKILL;

// Waits up to limit for the child to end: its exit code, or none.
Optional<int> exit_within(CuBitPort::ChildProcess& child, AK::Duration limit)
{
    auto waited = AK::Duration::zero();
    while (waited < limit) {
        if (auto code = child.exit_code_if_ended(); code.has_value())
            return code;
        (void)Core::System::sleep_ms(poll_interval.to_milliseconds());
        waited += poll_interval;
    }
    return child.exit_code_if_ended();
}

void expect_refused(StringView what, StringView program, CuBitPort::LadybirdParameters const& parameters,
    ReadonlySpan<CuBitPort::DelegatedPlace> places)
{
    auto launched = CuBitPort::launch_program(program, parameters, {}, places);
    say(ByteString::formatted("procmgr launches {} ({})", program, what), !launched.is_error());
    if (launched.is_error()) {
        auto line = ByteString::formatted("ladybird-sandbox-check: launch_program: {}\n", launched.error());
        cubit_debug_write(line.characters(), line.length());
        return;
    }
    auto program_run = launched.release_value();
    auto code = exit_within(program_run.process, refusal_limit);
    // Refused: it exits with an error of its own (LibMain's 1), not stopped
    // (a fault or a kill reads as 128 + SIGKILL, compat/launch).
    say(ByteString::formatted("a WebContent with {} refuses to run (exit code {})", what,
            code.has_value() ? ByteString::number(*code) : ByteString { "none: still running" }),
        code.has_value() && *code > 0 && *code < stopped_exit_code);
    if (!code.has_value())
        (void)program_run.process.kill();
}

}

ErrorOr<int> ladybird_main(Main::Arguments)
{
    Core::EventLoop loop;
    auto own = CuBitPort::own_parameters();
    say("reads its own Ladybird_Parameters"sv, !own.is_error() && !own.value().profile.is_empty());
    if (own.is_error() || own.value().profile.is_empty()) {
        auto verdict = "LADYBIRD-SANDBOX-CHECK: FAIL\n"sv;
        cubit_debug_write(verdict.characters_without_null_termination(), verdict.length());
        return 1;
    }
    // What the Hub gives a WebContent (compat/webview/Process.cpp): the
    // read-only bundle (so realpath() on share/Lagom/fonts succeeds), no profile.
    auto parameters = own.release_value();
    auto profile = parameters.profile;
    parameters.profile = {};
    Vector<CuBitPort::DelegatedPlace> own_places { { parameters.install_root, CuBitPort::DelegatedPlace::Access::Read } };
    Vector<CuBitPort::DelegatedPlace> with_profile = own_places;
    with_profile.append({ profile, CuBitPort::DelegatedPlace::Access::ReadWrite });

    expect_refused("the profile read-write"sv, "ladybird-webcontent.app"sv, parameters, with_profile.span());
    expect_refused("the network"sv, "ladybird-webcontent-network.app"sv, parameters, own_places.span());

    auto launched = CuBitPort::launch_program("ladybird-webcontent.app"sv, parameters, {}, own_places.span());
    say("procmgr launches ladybird-webcontent.app as the Hub does"sv, !launched.is_error());
    if (!launched.is_error()) {
        auto program_run = launched.release_value();
        auto code = exit_within(program_run.process, running_proof);
        say(ByteString::formatted("a WebContent holding only its own starts and keeps running ({})",
                code.has_value() ? ByteString::formatted("it ended, exit code {}", *code) : ByteString { "running" }),
            !code.has_value());
        if (!code.has_value()) {
            (void)program_run.process.kill();
            (void)program_run.process.wait_for_exit();
        }
    }

    auto verdict = failures == 0 ? "LADYBIRD-SANDBOX-CHECK: PASS\n"sv : "LADYBIRD-SANDBOX-CHECK: FAIL\n"sv;
    cubit_debug_write(verdict.characters_without_null_termination(), verdict.length());
    return failures == 0 ? 0 : 1;
}
