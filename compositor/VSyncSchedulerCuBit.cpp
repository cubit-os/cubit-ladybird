/*
 * Ladybird's Compositor on CuBit: its frames paced by the display's latch,
 * not a timer grid of its own (WEB-006, LAT-002).
 *
 * Upstream's Linux scheduler (TimerVSyncScheduler, Services/Compositor/
 * VSyncScheduler.cpp) ticks on demand but rounds every tick up to a fixed
 * grid of 1/refresh anchored at its first use, unrelated to when the screen
 * latches. A frame finished just after Desktop composed waits a whole
 * refresh, and on average half of one. This file replaces that one when
 * Ladybird is built for CuBit (the port's Qt-free CMake swaps the source;
 * nothing in Ladybird's tree changes) and implements the same seam,
 * create_vsync_scheduler.
 *
 * Desktop publishes, per display, the last latch, the refresh period and
 * how long before a latch it starts composing (Display_Timing_Publication,
 * a read-only page granted to the Compositor's manifest).
 * cubit_display_timing_fire_at applies Compositor_Pacing (proved): start
 * at the next latch less Desktop's lead, this Compositor's own frame cost
 * and the margin. When that is already past, or the grid is unknown or
 * stale (a quiet desktop), the tick fires at once. Ticks are only ever
 * armed on demand (schedule), and at most one per refresh.
 *
 * Without the publication (an older system, or none granted), it keeps
 * upstream's behaviour exactly: the timer grid.
 *
 * Copyright (C) 2026 Jon Andrew
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <AK/Assertions.h>
#include <AK/Math.h>
#include <Compositor/VSyncScheduler.h>
#include <LibCore/Timer.h>

extern "C" {

// Display_Timing_C (CuBit, userspace/lib/compositor/display_timing_c.ads).
struct cubit_display_timing {
    u64 fire_us;
    u64 latch_us;
    u64 period_us;
    u64 lead_us;
};
int cubit_display_timing_fire_at(void const* page, unsigned display, u64 now_us, u64 cost_us,
    cubit_display_timing* out) __attribute__((weak));
// The page's address from the startup table, or null when none was granted.
void const* cubit_display_timing_page(void) __attribute__((weak));
}

namespace Compositor {

static constexpr i64 NANOSECONDS_PER_MICROSECOND = 1'000;
static constexpr i64 NANOSECONDS_PER_SECOND = 1'000'000'000;
// The frame cost estimate decays by 1/COST_DECAY of itself per frame, as
// Compositor_Pacing's does, and a tick beyond MAXIMUM_COST_US (a stall) is
// not a pacing input.
static constexpr u64 COST_DECAY = 16;
static constexpr u64 MAXIMUM_COST_US = 100'000;
// Two ticks are at least this share of a refresh apart (in eighths), so a
// frame that lands late never doubles up with the next refresh's.
static constexpr u64 MINIMUM_SPACING_EIGHTHS = 6;
static constexpr u64 EIGHTHS = 8;
static constexpr unsigned DEFAULT_DISPLAY = 0;

static u64 microseconds(MonotonicTime time)
{
    return static_cast<u64>(time.nanoseconds() / NANOSECONDS_PER_MICROSECOND);
}

class LatchVSyncScheduler final : public VSyncScheduler {
public:
    AK_ALLOC_WITH_KMALLOC;

    LatchVSyncScheduler(void const* page, unsigned display, Function<void(MonotonicTime)>&& tick_callback)
        : m_page(page)
        , m_display(display)
        , m_tick_callback(move(tick_callback))
        , m_timer(Core::Timer::create_single_shot(AK::Duration::from_milliseconds(0), [this] {
            fire();
        }))
    {
    }

    virtual ~LatchVSyncScheduler() override
    {
        m_timer->on_timeout = {};
        m_timer->stop();
    }

    virtual void schedule(double refresh_rate) override
    {
        VERIFY(refresh_rate == refresh_rate);
        VERIFY(refresh_rate > 0);
        VERIFY(refresh_rate < AK::Infinity<double>);
        m_refresh_rate = refresh_rate;
        if (m_timer->is_active())
            return;

        auto now = MonotonicTime::now();
        auto now_us = microseconds(now);
        cubit_display_timing timing {};
        u64 fire_us = now_us;
        u64 period_us = interval_us();
        if (m_page && cubit_display_timing_fire_at(m_page, m_display, now_us, m_cost_us, &timing) && timing.period_us != 0) {
            fire_us = timing.fire_us;
            period_us = timing.period_us;
        } else {
            // No latch to aim for: upstream's grid.
            fire_us = next_grid_tick_us(now_us);
        }
        // At most one tick per refresh.
        if (m_last_tick_us != 0) {
            auto spacing = period_us * MINIMUM_SPACING_EIGHTHS / EIGHTHS;
            fire_us = max(fire_us, m_last_tick_us + spacing);
        }
        m_timer->restart(AK::Duration::from_microseconds(static_cast<i64>(fire_us > now_us ? fire_us - now_us : 0)));
    }

    virtual Optional<MonotonicTime> most_recent_tick_time(MonotonicTime, double refresh_rate) override
    {
        if (!m_last_tick.has_value() || refresh_rate != m_refresh_rate)
            return {};
        return m_last_tick;
    }

private:
    u64 interval_us() const
    {
        return static_cast<u64>((static_cast<double>(NANOSECONDS_PER_SECOND) / m_refresh_rate) / NANOSECONDS_PER_MICROSECOND + 0.5);
    }

    // Upstream's fixed grid, anchored at the first tick.
    u64 next_grid_tick_us(u64 now_us)
    {
        auto interval = interval_us();
        if (m_grid_anchor_us == 0)
            m_grid_anchor_us = now_us + interval;
        if (m_grid_anchor_us > now_us)
            return m_grid_anchor_us;
        return m_grid_anchor_us + ((now_us - m_grid_anchor_us) / interval + 1) * interval;
    }

    void fire()
    {
        auto started = MonotonicTime::now();
        m_last_tick = started;
        m_last_tick_us = microseconds(started);
        m_tick_callback(started);
        // What this frame cost the Compositor's thread: the next tick
        // starts that much earlier (a decaying maximum).
        auto spent = microseconds(MonotonicTime::now()) - m_last_tick_us;
        auto decayed = m_cost_us - m_cost_us / COST_DECAY;
        m_cost_us = spent > MAXIMUM_COST_US ? min(decayed, MAXIMUM_COST_US) : min(max(spent, decayed), MAXIMUM_COST_US);
    }

    void const* m_page { nullptr };
    unsigned m_display { DEFAULT_DISPLAY };
    Function<void(MonotonicTime)> m_tick_callback;
    double m_refresh_rate { 60.0 };
    RefPtr<Core::Timer> m_timer;
    Optional<MonotonicTime> m_last_tick;
    u64 m_last_tick_us { 0 };
    u64 m_grid_anchor_us { 0 };
    u64 m_cost_us { 0 };
};

OwnPtr<VSyncScheduler> create_vsync_scheduler(Optional<u64> display_id, Function<void(MonotonicTime)>&& tick_callback)
{
    void const* page = cubit_display_timing_page ? cubit_display_timing_page() : nullptr;
    // Without the publication the latch scheduler finds no timing and keeps
    // to the grid, which is upstream's behaviour.
    if (!cubit_display_timing_fire_at)
        page = nullptr;
    auto display = static_cast<unsigned>(display_id.value_or(DEFAULT_DISPLAY));
    return make<LatchVSyncScheduler>(page, display, move(tick_callback));
}

}
