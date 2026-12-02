/*
 * Input to present, per input (LAT-002). Each key press, button press and
 * wheel notch the window sends is followed: when the window saw it, when
 * the Hub message left, when the page finished with it, when the first
 * frame after it arrived, when the window copied that frame and when the
 * window presented it. Microseconds of one monotonic clock throughout
 * (cubit_browser_now_us), the stamps Desktop's Compositor_Latency takes on
 * CuBit for the same hops.
 *
 * Which frame shows an input: the first one accepted after the page
 * finished with it (keys and clicks), or after it left (the wheel, which
 * the Compositor scrolls without the page). An input no frame follows
 * within EXPIRY_US changed nothing visible and is counted as unshown.
 *
 * Copyright (C) 2026 Jon Andrew
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <AK/ByteString.h>
#include <AK/Vector.h>
#include <AK/Mutex.h>
#include <stdio.h>

#include "cubit_browser.h"

namespace CuBitBrowser {

class Latency {
public:
    enum class Kind : u8 {
        Key,
        Button,
        Wheel,
    };

    static constexpr u64 EXPIRY_US = 2'000'000;
    // An input the page finished with (or a wheel notch sent) that no frame
    // followed within this changed nothing visible: it no longer holds the
    // window's input watermark. A few frames of the slowest refresh
    // (30 Hz: 33 ms each).
    static constexpr u64 UNSHOWN_AFTER_US = 100'000;
    // Samples kept per stage; beyond it the oldest are overwritten.
    static constexpr size_t SAMPLE_CAPACITY = 65'536;
    // Inputs followed at once; beyond it the oldest is counted unshown.
    static constexpr size_t PENDING_CAPACITY = 256;

    ~Latency();
    void open_log(char const* path);

    // The window thread, as it hands an input over: tag is the window's
    // serial for it, held until the input is shown or settles.
    void expect(u64 input_id, u64 tag, u64 now_us);
    u64 first_unsettled(u64 now_us);
    void sent(u64 input_id, u64 view_id, Kind, u64 input_us, u64 sent_us);
    void handled(u64 input_id, u64 now_us);
    void frame(u64 view_id, u64 now_us);
    void copied(u64 view_id, u64 now_us);
    void presented(u64 view_id, u64 now_us, u64 damage_pixels, u64 full_pixels);
    void report(cb_latency_report&);

private:
    struct Pending {
        u64 input_id { 0 };
        u64 view_id { 0 };
        Kind kind { Kind::Key };
        u64 input_us { 0 };
        u64 sent_us { 0 };
        u64 handled_us { 0 };
        u64 frame_us { 0 };
        u64 copy_us { 0 };
        u64 tag { 0 };
    };
    struct Expected {
        u64 input_id { 0 };
        u64 tag { 0 };
        u64 since_us { 0 };
    };
    struct Samples {
        Vector<u64> values;
        size_t next { 0 };
        u64 count { 0 };
        void add(u64);
    };

    void expire(u64 now_us);
    void log(Pending const&, u64 present_us);

    Mutex m_lock;
    Vector<Pending> m_pending;
    // Handed over, not sent yet (the core thread sends it).
    Vector<Expected> m_expected;
    Samples m_stage[CB_STAGE_COUNT];
    u64 m_inputs { 0 };
    u64 m_unshown { 0 };
    u64 m_frames { 0 };
    u64 m_damage_pixels { 0 };
    u64 m_full_pixels { 0 };
    FILE* m_log { nullptr };
};

}
