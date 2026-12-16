/*
 * CuBit Ladybird port
 * Copyright (C) 2026 Jon Andrew
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The CuBit sandbox of Ladybird's helpers (WEB-006): RequestServer,
 * WebContent, ImageDecoder and the Compositor. It replaces upstream's Linux
 * sandbox (Services/<Helper>/SandboxLinux.cpp, and Services/
 * RendererSandboxLinux.cpp for WebContent: NO_NEW_PRIVS, Landlock, seccomp,
 * /proc/self) when Ladybird is built for CuBit (cmake/CMakeLists.txt's
 * cubit_source_swaps, each guarded by its upstream file's hash; the target's
 * CUBIT_SANDBOX_* definition picks the entry point compiled). Upstream's
 * SandboxUnimplemented.cpp is never used: a helper never runs unconfined.
 *
 * On CuBit a process holds only what its manifest requested and its
 * launcher delegated, and nothing can widen that later (no ambient
 * authority to drop). So the sandbox verifies, fail-closed, that what this
 * helper holds is no more than its kind of helper may hold, and refuses to
 * run otherwise:
 *  - WebContent, ImageDecoder, Compositor: no network, no place to write,
 *    no profile; read-only, the bundle and ICU's data;
 *  - RequestServer: also the network, its certificates' place read-only,
 *    and, read-write, <profile>/cache and nothing else of the profile.
 * What it holds comes from <cubit/confinement.h>: every startup table entry
 * (compared by binding name and kind; any entry the table below does not
 * list is refused, a kind added to CuBit later included) and every
 * filesystem scope the filesystem service enforces for it (its manifest's
 * and the delegated ones). If that cannot be read, the helper refuses too.
 * It logs one line naming what it verified, or the grant it refused, on its
 * stderr: its own unix.stderr outlet, which CuBit's libc records in logstore
 * under the helper's own identity (its launcher lends it no ring), so a
 * refusal is in logstore's last words for that helper.
 *
 * Not covered yet: capabilities that arrive later over IPC (the channels
 * the Hub introduces); an endpoint is known by its binding, not the service
 * role behind it. Narrowing after start-up (dropping what only start-up
 * needs) is the next slice.
 *
 * --disable-sandbox cannot reach a helper: a helper's argv carries only what
 * its manifest maps, and none maps it (manifests/<Helper>.ccl).
 */

#include <AK/ByteString.h>
#include <AK/Error.h>
#include <AK/Format.h>
#include <AK/Span.h>
#include <AK/StringBuilder.h>
#include <AK/StringView.h>
#include <AK/Vector.h>
#include <cubit/confinement.h>
#include <errno.h>

#include "../launch/LadybirdLaunch.h"

#if defined(CUBIT_SANDBOX_REQUESTSERVER)
#    include <RequestServer/Sandbox.h>
#elif defined(CUBIT_SANDBOX_WEBCONTENT)
#    include <Services/RendererSandbox.h>
#elif defined(CUBIT_SANDBOX_IMAGEDECODER)
#    include <ImageDecoder/Sandbox.h>
#elif defined(CUBIT_SANDBOX_COMPOSITOR)
#    include <Compositor/Sandbox.h>
#    if defined(USE_FONTCONFIG)
#        include <LibGfx/Font/GlobalFontConfig.h>
#    endif
#elif defined(CUBIT_SANDBOX_MEDIASERVER)
#    include <MediaServer/Sandbox.h>
#elif defined(CUBIT_SANDBOX_AUDIOSERVER)
#    include <AudioServer/Sandbox.h>
#elif defined(CUBIT_SANDBOX_VIDEODECODERSERVER)
#    include <VideoDecoderServer/Sandbox.h>
#else
#    error "SandboxCuBit.cpp: the target names no helper (CUBIT_SANDBOX_*)"
#endif

namespace CuBitSandbox {

namespace {

enum class Helper {
    RequestServer,
    WebContent,
    ImageDecoder,
    Compositor,
    MediaServer,
    AudioServer,
    VideoDecoderServer,
};

StringView helper_name(Helper helper)
{
    switch (helper) {
    case Helper::RequestServer:
        return "RequestServer"sv;
    case Helper::WebContent:
        return "WebContent"sv;
    case Helper::ImageDecoder:
        return "ImageDecoder"sv;
    case Helper::Compositor:
        return "Compositor"sv;
    case Helper::MediaServer:
        return "MediaServer"sv;
    case Helper::AudioServer:
        return "AudioServer"sv;
    case Helper::VideoDecoderServer:
        return "VideoDecoderServer"sv;
    }
    VERIFY_NOT_REACHED();
}

// A startup table entry a helper may hold: its manifest's binding name and
// kind (manifests/<Helper>.ccl), or the kernel's self entries.
struct ExpectedCapability {
    StringView name;
    u8 kind;
    bool request_server_only { false };
    bool compositor_only { false };
    bool audio_server_only { false };
};

constexpr ExpectedCapability expected_capabilities[] = {
    // The kernel's own, named by the launcher (Startup_Tables.Self_Text).
    { "self"sv, CUBIT_CAPABILITY_ENDPOINT },
    { "self-recv"sv, CUBIT_CAPABILITY_ENDPOINT_RECV },
    { "self-process"sv, CUBIT_CAPABILITY_PROCESS },
    // Every helper's: its launch channel's broker, its offerable self, its
    // read-only ICU/bundle filesystem endpoint, and its log.
    { "launcher"sv, CUBIT_CAPABILITY_ENDPOINT },
    { "self-offer"sv, CUBIT_CAPABILITY_ENDPOINT },
    { "filesystem"sv, CUBIT_CAPABILITY_ENDPOINT },
    { "logstore"sv, CUBIT_CAPABILITY_ENDPOINT },
    // RequestServer's outbound TCP.
    { "network"sv, CUBIT_CAPABILITY_NETWORK, true, false, false },
    // The Compositor's display timing page (read-only).
    { "display-timing"sv, CUBIT_CAPABILITY_PUBLICATION, false, true, false },
    // AudioServer's CuBit mixer endpoint (optional).
    { "mixer"sv, CUBIT_CAPABILITY_ENDPOINT, false, false, true },
};

StringView kind_name(u8 kind)
{
    switch (kind) {
    case CUBIT_CAPABILITY_ENDPOINT:
        return "endpoint"sv;
    case CUBIT_CAPABILITY_NETWORK:
        return "network"sv;
    case CUBIT_CAPABILITY_PROCESS:
        return "process"sv;
    case CUBIT_CAPABILITY_PUBLICATION:
        return "publication"sv;
    case CUBIT_CAPABILITY_FRAMEBUFFER:
        return "framebuffer"sv;
    case CUBIT_CAPABILITY_RENDER:
        return "render"sv;
    case CUBIT_CAPABILITY_ENDPOINT_RECV:
        return "endpoint-recv"sv;
    case CUBIT_CAPABILITY_MEMORY:
        return "memory"sv;
    default:
        return "other"sv;
    }
}

ByteString rights_text(u8 rights)
{
    StringBuilder builder;
    auto add = [&](u8 bit, StringView name) {
        if ((rights & bit) == 0)
            return;
        if (!builder.is_empty())
            builder.append('+');
        builder.append(name);
    };
    add(CUBIT_PLACE_READ, "read"sv);
    add(CUBIT_PLACE_WRITE, "write"sv);
    add(CUBIT_PLACE_EXECUTE, "execute"sv);
    add(CUBIT_PLACE_CREATE, "create"sv);
    if (builder.is_empty())
        return "none";
    return builder.to_byte_string();
}

// A place as the Hub delegates it (compat/webview/Process.cpp): a file's
// directory, the text before its last '/'.
Optional<ByteString> place_of(ByteString const& file)
{
    auto slash = file.find_last('/');
    if (!slash.has_value() || *slash == 0)
        return {};
    return file.substring(0, *slash);
}

StringView without_trailing_slash(StringView name)
{
    while (name.length() > 1 && name.ends_with('/'))
        name = name.substring_view(0, name.length() - 1);
    return name;
}

bool same_place(StringView held, StringView expected)
{
    return !expected.is_empty() && without_trailing_slash(held) == without_trailing_slash(expected);
}

// The read-write rights a delegated ReadWrite place carries, at most.
constexpr u8 read_write_rights = CUBIT_PLACE_READ | CUBIT_PLACE_WRITE | CUBIT_PLACE_CREATE;

void report(StringView line)
{
    warnln("{}", line);
}

ErrorOr<void> refuse(Helper helper, ByteString const& what)
{
    report(ByteString::formatted("CuBit sandbox: {}: refusing to run: {}", helper_name(helper), what));
    return Error::from_errno(EPERM);
}

// What this helper holds, against what its kind may hold. stage names the
// point in its start-up, for the log line.
ErrorOr<void> verify_confinement(Helper helper, StringView stage)
{
    static cubit_confinement held;
    auto outcome = cubit_confinement_read(&held);
    if (outcome != CUBIT_CONFINEMENT_READ)
        return refuse(helper, ByteString::formatted("what it holds cannot be read (cubit_confinement_read: {})", outcome));

    auto parameters_or_error = CuBitPort::own_parameters();
    if (parameters_or_error.is_error())
        return refuse(helper, ByteString::formatted("its parameters cannot be read ({})", parameters_or_error.error()));
    auto parameters = parameters_or_error.release_value();

    StringBuilder verified;
    verified.appendff("CuBit sandbox: {}: confined ({}): capabilities", helper_name(helper), stage);

    for (u32 i = 0; i < held.capability_count; ++i) {
        auto const& entry = held.capabilities[i];
        StringView name { entry.name, __builtin_strlen(entry.name) };
        bool expected = false;
        for (auto const& allowed : expected_capabilities) {
            if (allowed.name != name || allowed.kind != entry.kind)
                continue;
            if (allowed.request_server_only && helper != Helper::RequestServer)
                continue;
            if (allowed.compositor_only && helper != Helper::Compositor)
                continue;
            if (allowed.audio_server_only && helper != Helper::AudioServer)
                continue;
            expected = true;
            break;
        }
        if (!expected)
            return refuse(helper, ByteString::formatted("it holds '{}' ({}, kind {}, {}), which a {} must not",
                name, kind_name(entry.kind), entry.kind,
                entry.state == CUBIT_CAPABILITY_GRANTED ? "granted"sv : "absent"sv, helper_name(helper)));
        verified.appendff(" {}{}", name, entry.state == CUBIT_CAPABILITY_GRANTED ? ""sv : "(absent)"sv);
    }

    // The places each helper may read, and (RequestServer) the one it may write.
    // ImageDecoder, MediaServer, and AudioServer hold ICU data (read-only) only.
    Vector<ByteString> readable;
    Optional<ByteString> writable;
    if (auto data = place_of(parameters.icu_data); data.has_value())
        readable.append(data.release_value());
    if (helper == Helper::WebContent || helper == Helper::Compositor) {
        if (!parameters.install_root.is_empty())
            readable.append(parameters.install_root);
    } else if (helper == Helper::RequestServer) {
        if (auto certificates = place_of(parameters.certificate); certificates.has_value())
            readable.append(certificates.release_value());
        if (!parameters.profile.is_empty())
            writable = ByteString::formatted("{}/cache", parameters.profile);
    }

    verified.append("; places"sv);
    for (u32 i = 0; i < held.place_count; ++i) {
        auto const& place = held.places[i];
        StringView name { place.name, __builtin_strlen(place.name) };
        if (name.is_empty())
            return refuse(helper, ByteString::formatted("it holds the whole namespace ({})", rights_text(place.rights)));
        bool expected = false;
        if (place.rights == CUBIT_PLACE_READ) {
            for (auto const& allowed : readable) {
                if (same_place(name, allowed)) {
                    expected = true;
                    break;
                }
            }
        }
        if (!expected && writable.has_value() && same_place(name, *writable)
            && (place.rights & ~read_write_rights) == 0)
            expected = true;
        if (!expected)
            return refuse(helper, ByteString::formatted("it holds {} ({}), which a {} must not",
                name, rights_text(place.rights), helper_name(helper)));
        verified.appendff(" {} ({})", name, rights_text(place.rights));
    }
    if (held.place_count == 0)
        verified.append(" none"sv);

    report(verified.string_view());
    return {};
}

}

}

#if defined(CUBIT_SANDBOX_REQUESTSERVER)
namespace RequestServer {

ErrorOr<void> apply_sandbox(StringView, Vector<ByteString> const&, Vector<ByteString> const&, Optional<StringView>)
{
    return CuBitSandbox::verify_confinement(CuBitSandbox::Helper::RequestServer, "serving"sv);
}

}
#elif defined(CUBIT_SANDBOX_WEBCONTENT)
namespace RendererSandbox {

ErrorOr<void> apply_sandbox(StringView)
{
    return CuBitSandbox::verify_confinement(CuBitSandbox::Helper::WebContent, "serving"sv);
}

}
#elif defined(CUBIT_SANDBOX_IMAGEDECODER)
namespace ImageDecoder {

ErrorOr<void> apply_sandbox(StringView)
{
    return CuBitSandbox::verify_confinement(CuBitSandbox::Helper::ImageDecoder, "serving"sv);
}

}
#elif defined(CUBIT_SANDBOX_COMPOSITOR)
namespace Compositor {

#    if defined(AK_OS_LINUX)
// Upstream's first step, before the GPU driver starts threads: fontconfig
// starts while its configuration can still be read (as upstream), and the
// confinement is checked before the driver runs.
ErrorOr<void> restrict_filesystem(StringView)
{
#        if defined(USE_FONTCONFIG)
    (void)Gfx::GlobalFontConfig::the();
#        endif
    return CuBitSandbox::verify_confinement(CuBitSandbox::Helper::Compositor, "before its GPU driver"sv);
}
#    endif

ErrorOr<void> apply_sandbox(StringView, StringView, StringView)
{
    return CuBitSandbox::verify_confinement(CuBitSandbox::Helper::Compositor, "serving"sv);
}

}
#elif defined(CUBIT_SANDBOX_MEDIASERVER)
namespace MediaServer {

ErrorOr<void> apply_sandbox(StringView)
{
    return CuBitSandbox::verify_confinement(CuBitSandbox::Helper::MediaServer, "serving"sv);
}

}
#elif defined(CUBIT_SANDBOX_AUDIOSERVER)
namespace AudioServer {

ErrorOr<void> apply_sandbox(StringView)
{
    return CuBitSandbox::verify_confinement(CuBitSandbox::Helper::AudioServer, "serving"sv);
}

}
#elif defined(CUBIT_SANDBOX_VIDEODECODERSERVER)
namespace VideoDecoderServer {

#    if defined(AK_OS_LINUX)
ErrorOr<void> restrict_filesystem(bool)
{
    return CuBitSandbox::verify_confinement(CuBitSandbox::Helper::VideoDecoderServer, "before decoder init"sv);
}
#    endif

ErrorOr<void> apply_sandbox(StringView)
{
    return CuBitSandbox::verify_confinement(CuBitSandbox::Helper::VideoDecoderServer, "serving"sv);
}

}
#endif
