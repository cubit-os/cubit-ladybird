/*
 * Copyright (C) 2026 Jon Andrew
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <AK/QuickSort.h>

#include "Latency.h"

namespace CuBitBrowser {

static constexpr u64 PERCENT_50 = 50;
static constexpr u64 PERCENT_90 = 90;
static constexpr u64 PERCENT_99 = 99;
static constexpr u64 PERCENT_ALL = 100;

static char const* kind_name(Latency::Kind kind)
{
    switch (kind) {
    case Latency::Kind::Key:
        return "key";
    case Latency::Kind::Button:
        return "button";
    case Latency::Kind::Wheel:
        return "wheel";
    }
    VERIFY_NOT_REACHED();
}

Latency::~Latency()
{
    if (m_log)
        fclose(m_log);
}

void Latency::open_log(char const* path)
{
    MutexLocker locker(m_lock);
    if (!path || !*path)
        return;
    m_log = fopen(path, "w");
    if (m_log)
        fprintf(m_log, "input,kind,view,input_us,sent_us,handled_us,frame_us,copy_us,present_us\n");
}

void Latency::Samples::add(u64 value)
{
    if (values.size() < SAMPLE_CAPACITY)
        values.append(value);
    else
        values[next] = value;
    next = (next + 1) % SAMPLE_CAPACITY;
    ++count;
}

void Latency::expect(u64 input_id, u64 tag, u64 now_us)
{
    if (tag == 0)
        return;
    MutexLocker locker(m_lock);
    m_expected.remove_all_matching([&](Expected const& expected) { return now_us - expected.since_us >= EXPIRY_US; });
    if (m_expected.size() >= PENDING_CAPACITY)
        m_expected.remove(0);
    m_expected.append({ .input_id = input_id, .tag = tag, .since_us = now_us });
}

u64 Latency::first_unsettled(u64 now_us)
{
    MutexLocker locker(m_lock);
    u64 first = 0;
    auto consider = [&](u64 tag) {
        if (tag != 0 && (first == 0 || tag < first))
            first = tag;
    };
    for (auto const& expected : m_expected) {
        if (now_us - expected.since_us < EXPIRY_US)
            consider(expected.tag);
    }
    for (auto const& pending : m_pending) {
        // Shown: closed by a present (gone from the list). Unshown: the page
        // finished with it, or it scrolled, and no frame came.
        auto done_us = pending.kind == Kind::Wheel ? pending.sent_us : pending.handled_us;
        auto settled = pending.frame_us == 0 && done_us != 0 && now_us - done_us >= UNSHOWN_AFTER_US;
        if (!settled && now_us - pending.sent_us < EXPIRY_US)
            consider(pending.tag);
    }
    return first;
}

void Latency::sent(u64 input_id, u64 view_id, Kind kind, u64 input_us, u64 sent_us)
{
    MutexLocker locker(m_lock);
    expire(sent_us);
    if (m_pending.size() >= PENDING_CAPACITY) {
        m_pending.remove(0);
        ++m_unshown;
    }
    u64 tag = 0;
    m_expected.remove_all_matching([&](Expected const& expected) {
        if (expected.input_id != input_id)
            return false;
        tag = expected.tag;
        return true;
    });
    m_pending.append({ .input_id = input_id, .view_id = view_id, .kind = kind, .input_us = input_us, .sent_us = sent_us, .tag = tag });
    ++m_inputs;
}

void Latency::handled(u64 input_id, u64 now_us)
{
    MutexLocker locker(m_lock);
    for (auto& pending : m_pending) {
        if (pending.input_id == input_id && pending.handled_us == 0)
            pending.handled_us = now_us;
    }
}

void Latency::frame(u64 view_id, u64 now_us)
{
    MutexLocker locker(m_lock);
    for (auto& pending : m_pending) {
        if (pending.view_id != view_id || pending.frame_us != 0)
            continue;
        auto shows_it = pending.kind == Kind::Wheel ? pending.sent_us != 0 : pending.handled_us != 0;
        if (shows_it)
            pending.frame_us = now_us;
    }
}

void Latency::copied(u64 view_id, u64 now_us)
{
    MutexLocker locker(m_lock);
    for (auto& pending : m_pending) {
        if (pending.view_id == view_id && pending.frame_us != 0 && pending.copy_us == 0)
            pending.copy_us = now_us;
    }
}

void Latency::presented(u64 view_id, u64 now_us, u64 damage_pixels, u64 full_pixels)
{
    MutexLocker locker(m_lock);
    ++m_frames;
    m_damage_pixels += damage_pixels;
    m_full_pixels += full_pixels;
    m_pending.remove_all_matching([&](Pending const& pending) {
        if (pending.view_id != view_id || pending.copy_us == 0)
            return false;
        m_stage[CB_STAGE_INPUT_TO_SENT].add(pending.sent_us - pending.input_us);
        if (pending.handled_us != 0)
            m_stage[CB_STAGE_SENT_TO_HANDLED].add(pending.handled_us - pending.sent_us);
        m_stage[CB_STAGE_SENT_TO_FRAME].add(pending.frame_us - pending.sent_us);
        m_stage[CB_STAGE_FRAME_TO_COPY].add(pending.copy_us - pending.frame_us);
        m_stage[CB_STAGE_COPY_TO_PRESENT].add(now_us - pending.copy_us);
        m_stage[CB_STAGE_INPUT_TO_PRESENT].add(now_us - pending.input_us);
        log(pending, now_us);
        return true;
    });
}

void Latency::expire(u64 now_us)
{
    m_pending.remove_all_matching([&](Pending const& pending) {
        if (now_us - pending.sent_us < EXPIRY_US)
            return false;
        ++m_unshown;
        log(pending, 0);
        return true;
    });
}

void Latency::log(Pending const& pending, u64 present_us)
{
    if (!m_log)
        return;
    fprintf(m_log, "%llu,%s,%llu,%llu,%llu,%llu,%llu,%llu,%llu\n", static_cast<unsigned long long>(pending.input_id),
        kind_name(pending.kind), static_cast<unsigned long long>(pending.view_id),
        static_cast<unsigned long long>(pending.input_us), static_cast<unsigned long long>(pending.sent_us),
        static_cast<unsigned long long>(pending.handled_us), static_cast<unsigned long long>(pending.frame_us),
        static_cast<unsigned long long>(pending.copy_us), static_cast<unsigned long long>(present_us));
    fflush(m_log);
}

static u64 percentile(Vector<u64> const& sorted, u64 percent)
{
    if (sorted.is_empty())
        return 0;
    auto index = (sorted.size() - 1) * percent / PERCENT_ALL;
    return sorted[index];
}

void Latency::report(cb_latency_report& report)
{
    MutexLocker locker(m_lock);
    for (size_t stage = 0; stage < CB_STAGE_COUNT; ++stage) {
        auto sorted = m_stage[stage].values;
        quick_sort(sorted);
        report.stage[stage] = {
            .count = m_stage[stage].count,
            .p50_us = percentile(sorted, PERCENT_50),
            .p90_us = percentile(sorted, PERCENT_90),
            .p99_us = percentile(sorted, PERCENT_99),
            .max_us = percentile(sorted, PERCENT_ALL),
        };
    }
    report.inputs = m_inputs;
    report.unshown = m_unshown;
    report.frames = m_frames;
    report.damage_pixels = m_damage_pixels;
    report.full_frame_pixels = m_full_pixels;
}

}
