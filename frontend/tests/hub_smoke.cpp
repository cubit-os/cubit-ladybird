/*
 * The browser core alone, headless: start the Hub, load each page, wait for
 * it to load and show, scroll it with the wheel, and save what the window
 * would show (PNG) with the core's latency report. Only the C interface
 * (cubit_browser.h) is used, as the window uses it.
 *   cubit-browser-smoke --hub PATH --theme PATH --out DIR [--size WxH]
 *       [--notches N] [--timeout SECONDS] URL...
 * Exit status 0: every page showed a frame and scrolling moved it.
 *
 * Copyright (C) 2026 Jon Andrew
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <AK/ByteString.h>
#include <AK/ConditionVariable.h>
#include <AK/Mutex.h>
#include <AK/Time.h>
#include <AK/Vector.h>
#include <LibCore/File.h>
#include <LibGfx/Bitmap.h>
#include <LibGfx/ImageFormats/PNGWriter.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cubit_browser.h"

static constexpr int DEFAULT_WIDTH = 1280;
static constexpr int DEFAULT_HEIGHT = 800;
static constexpr int DEFAULT_NOTCHES = 10;
static constexpr int DEFAULT_TIMEOUT_SECONDS = 60;
// A page has settled when it stopped loading and no frame came for this long.
static constexpr u64 SETTLE_US = 1'500'000;
static constexpr u64 FRAME_WAIT_US = 2'000'000;
static constexpr u64 MICROSECONDS_PER_SECOND = 1'000'000;
static constexpr u64 PHASE_SPREAD_US = 16'667;
static constexpr u32 OPAQUE = 0xFF000000;

static Mutex s_lock;
static ConditionVariable s_woken { s_lock };
static bool s_wake = false;

static void wake(void*)
{
    MutexLocker locker(s_lock);
    s_wake = true;
    s_woken.signal();
}

static void wait_for_wake(u64 timeout_us)
{
    MutexLocker locker(s_lock);
    if (!s_wake)
        (void)s_woken.wait_for(AK::Duration::from_microseconds(static_cast<i64>(timeout_us)));
    s_wake = false;
}

struct Window {
    int width { DEFAULT_WIDTH };
    int height { DEFAULT_HEIGHT };
    Vector<u32> pixels;
    cb_tab tab { CB_NO_TAB };
    u64 frames_copied { 0 };
    u64 last_frame_us { 0 };
    bool hub_gone { false };

    // Drain notices and copy the tab's frame as the window does.
    bool pump()
    {
        cb_notice notice {};
        bool copied = false;
        while (cubit_browser_next_notice(&notice)) {
            if (notice.kind == CB_NOTICE_HUB_GONE)
                hub_gone = true;
            if (notice.kind == CB_NOTICE_CLIPBOARD_READ)
                cubit_browser_answer_clipboard(notice.request, "", 0);
            if (notice.kind == CB_NOTICE_DIALOG)
                cubit_browser_answer_dialog(notice.tab, 0);
        }
        cb_rect damage {};
        if (cubit_browser_frame_damage(tab, width, height, &damage)
            && cubit_browser_copy_frame(tab, pixels.data(), width * 4, width, height, &damage)) {
            cubit_browser_presented(tab, cubit_browser_now_us());
            ++frames_copied;
            last_frame_us = cubit_browser_now_us();
            copied = true;
        }
        return copied;
    }

    cb_tab_state state() const
    {
        static cb_tab_state s_state;
        cubit_browser_tab_state(tab, &s_state);
        return s_state;
    }
};

static bool save_png(Window const& window, ByteString const& path)
{
    auto bitmap = Gfx::Bitmap::create(Gfx::BitmapFormat::BGRA8888, { window.width, window.height });
    if (bitmap.is_error())
        return false;
    for (int y = 0; y < window.height; ++y) {
        for (int x = 0; x < window.width; ++x)
            bitmap.value()->scanline(y)[x] = window.pixels[static_cast<size_t>(y) * window.width + x] | OPAQUE;
    }
    auto encoded = Gfx::PNGWriter::encode(*bitmap.value());
    if (encoded.is_error())
        return false;
    auto file = Core::File::open(path, Core::File::OpenMode::Write);
    if (file.is_error())
        return false;
    if (file.value()->write_until_depleted(encoded.value()).is_error())
        return false;
    (void)::fsync(file.value()->fd());
    return true;
}

static ByteString name_for(StringView url)
{
    auto host = url;
    if (auto start = host.find("://"sv); start.has_value())
        host = host.substring_view(*start + 3);
    if (auto end = host.find('/'); end.has_value())
        host = host.substring_view(0, *end);
    return host.replace("."sv, "-"sv, ReplaceMode::All).replace(":"sv, "-"sv, ReplaceMode::All);
}

static u64 hash_pixels(Window const& window)
{
    u64 hash = 1469598103934665603ULL; // FNV-1a
    for (auto pixel : window.pixels) {
        hash ^= pixel;
        hash *= 1099511628211ULL;
    }
    return hash;
}

int main(int argc, char** argv)
{
    char const* hub = nullptr;
    char const* theme = nullptr;
    ByteString out = ".";
    char const* latency_log = nullptr;
    int notches = DEFAULT_NOTCHES;
    double frames_per_second = 0;
    u64 timeout_us = DEFAULT_TIMEOUT_SECONDS * MICROSECONDS_PER_SECOND;
    Window window;
    Vector<char const*> urls;
    for (int i = 1; i < argc; ++i) {
        auto next = [&] { return i + 1 < argc ? argv[++i] : ""; };
        if (!strcmp(argv[i], "--hub"))
            hub = next();
        else if (!strcmp(argv[i], "--theme"))
            theme = next();
        else if (!strcmp(argv[i], "--out"))
            out = next();
        else if (!strcmp(argv[i], "--latency-log"))
            latency_log = next();
        else if (!strcmp(argv[i], "--fps"))
            frames_per_second = atof(next());
        else if (!strcmp(argv[i], "--notches"))
            notches = atoi(next());
        else if (!strcmp(argv[i], "--timeout"))
            timeout_us = static_cast<u64>(atoi(next())) * MICROSECONDS_PER_SECOND;
        else if (!strcmp(argv[i], "--size"))
            sscanf(next(), "%dx%d", &window.width, &window.height);
        else
            urls.append(argv[i]);
    }
    if (!hub || urls.is_empty()) {
        fprintf(stderr, "usage: cubit-browser-smoke --hub PATH --theme PATH --out DIR [--size WxH] URL...\n");
        return 2;
    }
    window.pixels.resize(static_cast<size_t>(window.width) * window.height);

    cb_start start {};
    start.hub_path = hub;
    start.theme_path = theme;
    start.wake = wake;
    start.latency_log = latency_log;
    start.frames_per_second = frames_per_second;
    if (!cubit_browser_start(&start)) {
        fprintf(stderr, "FAIL: the Hub did not start\n");
        return 1;
    }

    int failures = 0;
    for (auto const* url : urls) {
        auto started = cubit_browser_now_us();
        if (window.tab == CB_NO_TAB) {
            window.tab = cubit_browser_new_tab(url, strlen(url), window.width, window.height);
            cubit_browser_show(window.tab, 1);
        } else {
            cubit_browser_load(window.tab, url, strlen(url));
        }
        if (window.tab == CB_NO_TAB) {
            fprintf(stderr, "FAIL: no tab for %s\n", url);
            return 1;
        }
        // Loaded and settled, or out of time.
        auto frames_before = window.frames_copied;
        bool saw_loading = false;
        u64 loaded_at = 0;
        while (!window.hub_gone) {
            window.pump();
            auto now = cubit_browser_now_us();
            auto state = window.state();
            saw_loading |= state.loading != 0;
            if (state.loading)
                loaded_at = 0;
            else if (loaded_at == 0)
                loaded_at = now;
            // Settled: a post-load frame went quiet, or loaded for a while
            // (a page that animates forever never goes quiet, and a pre-load
            // blank frame must not satisfy the quiet check before the painted
            // frame lands).
            auto settled = window.frames_copied > frames_before && loaded_at != 0 && (saw_loading || now - started > SETTLE_US)
                && ((window.last_frame_us >= loaded_at && now - window.last_frame_us > SETTLE_US) || now - loaded_at > 2 * SETTLE_US);
            if (settled || now - started > timeout_us)
                break;
            wait_for_wake(FRAME_WAIT_US / 4);
        }
        auto state = window.state();
        auto load_ms = (cubit_browser_now_us() - started) / 1000;
        auto name = name_for({ url, strlen(url) });
        if (window.frames_copied == frames_before) {
            fprintf(stderr, "FAIL: %s showed no frame in %llu ms\n", url, static_cast<unsigned long long>(load_ms));
            ++failures;
            continue;
        }
        save_png(window, ByteString::formatted("{}/{}-top.png", out, name));
        auto top_hash = hash_pixels(window);

        // Scroll: one notch at a time, each waited for, then a pause of a
        // random part of a 60 Hz frame, so inputs land at every phase of
        // the Compositor's frame grid as a person's would.
        for (int i = 0; i < notches; ++i) {
            auto pause_until = cubit_browser_now_us() + static_cast<u64>(random()) % PHASE_SPREAD_US;
            while (cubit_browser_now_us() < pause_until) {
                window.pump();
                wait_for_wake(pause_until - cubit_browser_now_us());
            }
            cb_pointer wheel {};
            wheel.action = CB_POINTER_WHEEL;
            wheel.x = window.width / 2;
            wheel.y = window.height / 2;
            wheel.wheel_notches = -1;
            wheel.stamp_us = cubit_browser_now_us();
            cubit_browser_pointer(window.tab, &wheel);
            auto sent = cubit_browser_now_us();
            while (!window.pump() && cubit_browser_now_us() - sent < FRAME_WAIT_US)
                wait_for_wake(FRAME_WAIT_US);
        }
        // Let the last scroll's frames land.
        auto quiet_from = cubit_browser_now_us();
        while (cubit_browser_now_us() - quiet_from < SETTLE_US / 2) {
            window.pump();
            wait_for_wake(SETTLE_US / 4);
        }
        save_png(window, ByteString::formatted("{}/{}-scrolled.png", out, name));
        auto scrolled = hash_pixels(window) != top_hash;
        printf("PAGE %s title=\"%s\" url=%s load_ms=%llu saw_loading=%d frames=%u scrolled=%d\n", url, state.title,
            state.url, static_cast<unsigned long long>(load_ms), saw_loading ? 1 : 0, state.frames, scrolled ? 1 : 0);
        if (!scrolled) {
            fprintf(stderr, "FAIL: %s did not scroll\n", url);
            ++failures;
        }
    }

    cb_latency_report report {};
    cubit_browser_latency(&report);
    static char const* const stage_names[CB_STAGE_COUNT] = {
        "input_to_sent", "sent_to_handled", "sent_to_frame", "frame_to_copy", "copy_to_present", "input_to_present"
    };
    for (int stage = 0; stage < CB_STAGE_COUNT; ++stage) {
        auto const& s = report.stage[stage];
        printf("LATENCY %-17s n=%llu p50=%llu p90=%llu p99=%llu max=%llu us\n", stage_names[stage],
            static_cast<unsigned long long>(s.count), static_cast<unsigned long long>(s.p50_us),
            static_cast<unsigned long long>(s.p90_us), static_cast<unsigned long long>(s.p99_us),
            static_cast<unsigned long long>(s.max_us));
    }
    printf("FRAMES presented=%llu inputs=%llu unshown=%llu copied_pixels=%llu full_frame_pixels=%llu (%.1f%%)\n",
        static_cast<unsigned long long>(report.frames), static_cast<unsigned long long>(report.inputs),
        static_cast<unsigned long long>(report.unshown), static_cast<unsigned long long>(report.damage_pixels),
        static_cast<unsigned long long>(report.full_frame_pixels),
        report.full_frame_pixels ? 100.0 * report.damage_pixels / report.full_frame_pixels : 0.0);
    if (window.hub_gone) {
        fprintf(stderr, "FAIL: the Hub ended\n");
        ++failures;
    }
    printf("%s: %d failure(s)\n", failures ? "FAIL" : "PASS", failures);
    fflush(stdout);
    // The Hub ends with its connection; the process exit closes it.
    _exit(failures ? 1 : 0);
}
