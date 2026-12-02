/*
 * The browser core: Ladybird's Hub seen from the CuBit browser window. It
 * owns the Hub connection (HubLink) on a thread of its own, keeps each tab's
 * state and frames, follows each input to the frame that shows it, and
 * serves the C interface (cubit_browser.h) to the window's thread.
 *
 * Copyright (C) 2026 Jon Andrew
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <AK/ByteString.h>
#include <AK/HashMap.h>
#include <AK/OwnPtr.h>
#include <AK/Queue.h>
#include <AK/RefPtr.h>
#include <AK/Vector.h>
#include <LibCore/EventLoop.h>
#include <LibGfx/Color.h>
#include <LibGfx/Rect.h>
#include <AK/ConditionVariable.h>
#include <AK/Mutex.h>
#include <LibThreading/Thread.h>
#include <LibWebView/PageBackingStores.h>

#include "cubit_browser.h"
#include "HubLink.h"
#include "Stores.h"
#include "Latency.h"

namespace CuBitBrowser {

// A tab's state, shared by both threads (under BrowserCore::m_lock).
struct Tab {
    AK_ALLOC_WITH_KMALLOC;

    u64 view_id { 0 };
    // Frames (written by the core thread, read by the window's copy).
    WebView::PageBackingStores stores;
    u64 page_id { 0 };
    Gfx::IntRect damage;
    bool has_damage { false };
    bool needs_full_copy { true };
    Gfx::Color background { Gfx::Color::White };
    u32 frames { 0 };
    // The last copy's pixels and the tab's area, for the present's account.
    u64 last_copy_pixels { 0 };
    u64 area_pixels { 0 };
    // What the window shows of the tab.
    ByteString title;
    ByteString url;
    // The address whose first page frame the window has said it has (one
    // line per page, on standard error).
    ByteString frame_noted_url;
    ByteString hover;
    bool loading { false };
    bool can_go_back { false };
    bool can_go_forward { false };
    bool crashed { false };
    bool bookmarked { false };
    cb_cursor cursor { CB_CURSOR_DEFAULT };
    Gfx::IntSize viewport;
    // The last context menu's link, for "open in a new tab" (core thread).
    Optional<Web::HTML::PreparedNavigationDescriptor> context_link;
};

class BrowserCore {
public:
    static BrowserCore& the();

    // The window's thread.
    bool start(cb_start const&);
    void stop();
    cb_tab new_tab(StringView text, Gfx::IntSize);
    void post(Function<void(HubLink&)>);
    bool next_notice(cb_notice&);
    bool tab_state(cb_tab, cb_tab_state&);
    bool frame_damage(cb_tab, Gfx::IntSize area, cb_rect& damage);
    bool copy_frame(cb_tab, u32* destination, int pitch_bytes, Gfx::IntSize area, cb_rect const& region);
    void presented(cb_tab, u64 now_us);
    void latency(cb_latency_report&);
    u64 unsettled_input();
    void key(cb_tab, cb_key const&);
    void pointer(cb_tab, cb_pointer const&);
    void commit_text(cb_tab, StringView, u64 stamp_us);
    void load(cb_tab, StringView text);
    void resize(cb_tab, Gfx::IntSize);
    void show(cb_tab, bool focused);
    void close_tab(cb_tab);
    void open_context_link(cb_tab);
    void answer_dialog(cb_tab, bool accepted, StringView response = {});
    void toggle_bookmark(cb_tab);
    void set_device_pixel_ratio(double);
    double device_pixel_ratio();

    // The core's thread (HubLink).
    template<typename Callback>
    void with_tab(u64 view_id, Callback callback)
    {
        MutexLocker locker(m_lock);
        if (auto tab = m_tabs.get(view_id); tab.has_value())
            callback(**tab);
    }
    void add_tab(u64 view_id, Hub::ViewState const&, Gfx::IntSize);
    void apply_state(Tab&, Hub::ViewState const&);
    void release_backing_store(u64 page_id, i32 bitmap_id);
    void frame_arrived(Tab&, Gfx::IntRect damage);
    void input_handled(u64 input_id);
    void notify(cb_notice_kind, u64 view_id, StringView text = {}, u32 flags = 0);
    void notify(cb_notice&&);
    static void set_notice_text(cb_notice&, StringView);
    static void set_notice_detail(cb_notice&, StringView);
    void hub_gone();
    HubLink* hub() { return m_hub.ptr(); }
    Gfx::IntSize default_viewport() const { return m_default_viewport; }
    u64 adopt_new_view(Gfx::IntSize);
    void note_dialog(u64 view_id, cb_dialog_kind kind) { m_dialogs.set(view_id, kind); }
    Stores& stores() { return *m_stores; }
    // Whether each tab's page is bookmarked, after the URL or the
    // bookmarks changed.
    void refresh_bookmarked(Optional<u64> view_id = {});

private:
    BrowserCore() = default;
    intptr_t run_core_thread();
    bool connect_to_hub();
    void wake();
    Core::AnonymousBuffer system_theme() const;
    u64 send_key(u64 view_id, cb_key const&);
    u64 next_input_id() { return m_next_input_id++; }

    cb_start m_options {};
    ByteString m_hub_path;
    Vector<ByteString> m_hub_arguments;
    ByteString m_theme_path;
    RefPtr<Threading::Thread> m_thread;
    RefPtr<Core::WeakEventLoopReference> m_loop;
    RefPtr<HubLink> m_hub;

    Mutex m_lock;
    ConditionVariable m_changed { m_lock };
    bool m_started { false };
    bool m_start_failed { false };
    HashMap<u64, NonnullOwnPtr<Tab>> m_tabs;
    Queue<cb_notice> m_notices;
    Gfx::IntSize m_default_viewport { 1280, 800 };
    // Device pixels per CSS pixel: the window's density (HiDPI).
    double m_device_pixel_ratio { 1.0 };
    Latency m_latency;

    // The core thread's own.
    HashMap<u64, cb_dialog_kind> m_dialogs;
    ByteString m_data_directory;
    OwnPtr<Stores> m_stores;
    Atomic<u64> m_next_input_id { 1 };
};

}
