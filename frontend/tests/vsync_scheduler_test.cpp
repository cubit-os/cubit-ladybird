/*
 * The CuBit Compositor's latch scheduler (compositor/VSyncSchedulerCuBit.cpp)
 * against a stand-in display timing publication, hosted on Linux:
 *  - with no publication it keeps upstream's timer grid;
 *  - with a latch grid, a tick requested at any moment fires at the next
 *    latch less Desktop's lead, the frame's cost and the margin;
 *  - with a stale grid, it fires at once;
 *  - two requests never give two ticks within one refresh.
 * The stand-in computes cubit_display_timing_fire_at as Compositor_Pacing's
 * Compose_At does (CuBit's own is proved and tested in
 * userspace/lib/ui/tests/chrome); here what is checked is the scheduler.
 *
 * Copyright (C) 2026 Jon Andrew
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <AK/Vector.h>
#include <Compositor/VSyncScheduler.h>
#include <LibCore/EventLoop.h>
#include <LibCore/Timer.h>
#include <stdio.h>
#include <stdlib.h>

static constexpr u64 PERIOD_US = 16'667;
static constexpr u64 LEAD_US = 3'000;
static constexpr u64 MARGIN_US = 2'500; // Compositor_Pacing.Margin_Us
static constexpr u64 STALE_PERIODS = 4;  // Compositor_Pacing.Stale_Periods
// How late a timer may fire on a loaded host and still count as on time.
static constexpr u64 TOLERANCE_US = 2'000;
static constexpr int REQUESTS = 40;

struct StandIn {
    bool present { false };
    u64 latch_us { 0 };
    bool stale { false };
};
static StandIn s_timing;
static u64 now_us()
{
    return static_cast<u64>(MonotonicTime::now().nanoseconds() / 1000);
}

extern "C" {
struct cubit_display_timing {
    u64 fire_us, latch_us, period_us, lead_us;
};
void const* cubit_display_timing_page(void);
int cubit_display_timing_fire_at(void const* page, unsigned, u64 now, u64 cost_us, cubit_display_timing* out);

void const* cubit_display_timing_page(void)
{
    return s_timing.present ? &s_timing : nullptr;
}
int cubit_display_timing_fire_at(void const* page, unsigned, u64 now, u64 cost_us, cubit_display_timing* out)
{
    auto const& t = *static_cast<StandIn const*>(page);
    // A latch grid that keeps running from latch_us (or one long gone).
    auto latch = t.stale ? now - (STALE_PERIODS + 2) * PERIOD_US : t.latch_us + ((now - t.latch_us) / PERIOD_US) * PERIOD_US;
    auto known = now - latch <= STALE_PERIODS * PERIOD_US;
    auto next = latch + ((now - latch) / PERIOD_US + 1) * PERIOD_US;
    auto lead = cost_us + LEAD_US + MARGIN_US;
    *out = { known && next - lead > now ? next - lead : now, latch, PERIOD_US, LEAD_US };
    return 1;
}
}

static int s_failures = 0;
static void check(bool ok, char const* what)
{
    printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok)
        ++s_failures;
}

int main()
{
    srandom(1);

    struct Case {
        char const* name;
        bool present;
        bool stale;
    };
    for (auto c : { Case { "no publication: upstream's grid", false, false }, Case { "latch grid", true, false },
             Case { "stale grid", true, true } }) {
        // A loop of its own per case: a loop that was told to quit stays so.
        Core::EventLoop loop;
        s_timing = { c.present, now_us(), c.stale };
        Vector<u64> requested, fired;
        int remaining = REQUESTS;
        RefPtr<Core::Timer> request;
        auto scheduler = Compositor::create_vsync_scheduler({}, [&](MonotonicTime at) {
            fired.append(static_cast<u64>(at.nanoseconds() / 1000));
            if (--remaining == 0) {
                loop.quit(0);
                return;
            }
            request->restart(AK::Duration::from_milliseconds(static_cast<i64>(random() % (PERIOD_US / 1000) + 1)));
        });
        request = Core::Timer::create_single_shot(AK::Duration::from_milliseconds(0), [&] {
            requested.append(now_us());
            scheduler->schedule(1'000'000.0 / PERIOD_US);
            // A second request for the same frame changes nothing.
            scheduler->schedule(1'000'000.0 / PERIOD_US);
        });
        request->start();
        loop.exec();

        int on_time = 0, spaced = 0;
        u64 worst_wait = 0, total_wait = 0;
        for (size_t i = 0; i < fired.size() && i < requested.size(); ++i) {
            auto wait = fired[i] - requested[i];
            worst_wait = max(worst_wait, wait);
            total_wait += wait;
            u64 expected;
            if (!c.present) {
                expected = 0; // checked by spacing alone: the grid's ticks
            } else if (c.stale) {
                expected = requested[i];
            } else {
                auto r = requested[i];
                auto latch = s_timing.latch_us + ((r - s_timing.latch_us) / PERIOD_US) * PERIOD_US;
                auto next = latch + PERIOD_US;
                auto lead = LEAD_US + MARGIN_US; // the cost is small here
                expected = next - lead > r ? next - lead : r;
            }
            // Never within six eighths of a refresh of the previous tick.
            if (expected != 0 && i > 0)
                expected = max(expected, fired[i - 1] + PERIOD_US * 6 / 8);
            if (expected == 0 || (fired[i] + TOLERANCE_US >= expected && fired[i] <= expected + TOLERANCE_US + 1'000))
                ++on_time;
            if (i == 0 || fired[i] - fired[i - 1] >= PERIOD_US * 6 / 8 - TOLERANCE_US)
                ++spaced;
        }
        // How long after each tick Desktop composes (the next latch less its
        // lead): the frame's wait in between is latency the latch scheduler
        // removes. On the timer grid it is wherever the grid happens to fall.
        u64 compose_wait = 0;
        for (auto tick : fired) {
            auto latch = s_timing.latch_us + ((tick - s_timing.latch_us) / PERIOD_US + 1) * PERIOD_US;
            auto compose = latch - LEAD_US;
            compose_wait += compose > tick ? compose - tick : compose + PERIOD_US - tick;
        }
        printf("   mean wait from tick to Desktop's next composition: %llu us\n",
            static_cast<unsigned long long>(fired.is_empty() ? 0 : compose_wait / fired.size()));
        printf("== %s: ticks=%zu mean_wait_us=%llu worst_wait_us=%llu on_time=%d\n", c.name, fired.size(),
            static_cast<unsigned long long>(fired.is_empty() ? 0 : total_wait / fired.size()),
            static_cast<unsigned long long>(worst_wait), on_time);
        check(fired.size() == REQUESTS, "every request ticked, once");
        check(on_time >= REQUESTS * 9 / 10, "ticks fired when the publication says (90%)");
        check(spaced == static_cast<int>(fired.size()), "never two ticks within one refresh");
        if (c.stale)
            check(worst_wait <= PERIOD_US * 6 / 8 + TOLERANCE_US, "a stale grid waits for no latch");
    }
    printf("%s: %d failure(s)\n", s_failures ? "FAIL" : "PASS", s_failures);
    return s_failures ? 1 : 0;
}
