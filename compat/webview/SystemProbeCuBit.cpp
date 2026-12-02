/*
 * CuBit Ladybird port
 * Copyright (C) 2026 Jon Andrew
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The Hub's system probe on CuBit: WebView::SystemProbeClient::launch,
 * wrapped at link time (-Wl,--wrap of its mangled name, compat/CMakeLists.txt;
 * CuBit builds only).
 *
 * Upstream's Browser runs the SystemProbe helper once (Services/SystemProbe)
 * to describe the GPU through Vulkan, and FFmpeg for Vulkan video, for its
 * platform feature blocklist (LibWebView/PlatformFeatureDecisions.cpp). A
 * build that neither paints through Vulkan nor decodes video through it
 * reads nothing from that report: GPU painting is then the Compositor's own
 * finding, and the Vulkan features are not in the build. CuBit's builds are
 * such builds today (Skia on the CPU; no USE_VULKAN, no
 * USE_VULKAN_DMABUF_IMAGES), so the helper is not staged and has no
 * manifest, and the probe's only outcome would be "It could not be
 * launched", which the Hub logged as a failure and which made it discard
 * its cached facts at every start.
 *
 * Decided (phase e): not needed while the build paints and decodes without
 * Vulkan. The wrap then reports the empty facts such a probe would, without
 * a failure. Upstream's launch still runs (it finds no helper and spawns
 * nothing). A build that does use Vulkan calls upstream's launch unchanged,
 * so its missing helper is loud again, and SystemProbe then needs staging
 * with a manifest of its own (GPU, no network, no places but the bundle).
 */
#include <LibPlatformFeatures/Build.h>
#include <LibPlatformFeatures/SystemFacts.h>
#include <LibWebView/SystemProbeClient.h>

using WebView::SystemProbeClient;
using OnFinish = Function<void(PlatformFeatures::SystemFacts const&)>;

#define CUBIT_SYSTEM_PROBE_LAUNCH_SYMBOL "_ZN7WebView17SystemProbeClient6launchERKN2AK8OptionalIN3Gfx17GpuDeviceIdentityEEENS1_8FunctionIFvRKN16PlatformFeatures11SystemFactsEEEE"

// A static member function: the ABI of a free function (Itanium C++ ABI).
NonnullOwnPtr<SystemProbeClient> cubit_system_probe_launch(Optional<Gfx::GpuDeviceIdentity> const&, OnFinish)
    __asm__("__wrap_" CUBIT_SYSTEM_PROBE_LAUNCH_SYMBOL);
NonnullOwnPtr<SystemProbeClient> cubit_system_probe_launch_upstream(Optional<Gfx::GpuDeviceIdentity> const&, OnFinish)
    __asm__("__real_" CUBIT_SYSTEM_PROBE_LAUNCH_SYMBOL);

// Whether this build reads the probe's report at all.
static constexpr bool build_reads_probe = PlatformFeatures::this_build.paints_through_vulkan
    || PlatformFeatures::this_build.decodes_video_through_vulkan();

NonnullOwnPtr<SystemProbeClient> cubit_system_probe_launch(Optional<Gfx::GpuDeviceIdentity> const& device, OnFinish on_finish)
{
    if constexpr (build_reads_probe)
        return cubit_system_probe_launch_upstream(device, move(on_finish));
    return cubit_system_probe_launch_upstream(device, [on_finish = move(on_finish)](PlatformFeatures::SystemFacts const&) {
        // What a probe reports in a build without Vulkan: nothing.
        on_finish(PlatformFeatures::SystemFacts {});
    });
}
