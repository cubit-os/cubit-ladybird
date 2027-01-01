/*
 * Copyright (C) 2026 Jon Andrew
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <AK/Hex.h>
#include <AK/Time.h>
#include <LibCore/AnonymousBuffer.h>
#include <LibGfx/Bitmap.h>
#include <LibGfx/SystemTheme.h>
#include <LibIPC/Encoder.h>
#include <LibURL/Parser.h>
#include <LibWebView/SearchEngine.h>
#include <LibWebView/URL.h>
#include <string.h>

#include "BrowserCore.h"
#include "HubLaunch.h"
#include "KeyCodes.h"

namespace CuBitBrowser {

static constexpr u32 RGB_MASK = 0xFFFFFF;
static constexpr u32 BYTES_PER_PIXEL = 4;
// A wheel notch: three 40-pixel lines, and 120 120ths of a tick (InputEvent.h).
static constexpr double PIXELS_PER_NOTCH = 120;
static constexpr double TICK_120THS_PER_NOTCH = 120;
static constexpr double DEFAULT_FRAMES_PER_SECOND = 60;
static constexpr StringView DEFAULT_SEARCH_ENGINE = "DuckDuckGo"sv;


BrowserCore& BrowserCore::the()
{
    static BrowserCore* s_core = new BrowserCore;
    return *s_core;
}

static u64 now_us()
{
    return static_cast<u64>(MonotonicTime::now().nanoseconds() / 1000);
}

// Copies text into a fixed buffer, cut at a UTF-8 boundary.
static u32 copy_text(char* destination, size_t capacity, StringView text, u8& truncated)
{
    size_t length = text.length();
    truncated = 0;
    if (length >= capacity) {
        length = capacity - 1;
        // Back off continuation bytes, so no character is cut in two.
        while (length > 0 && (static_cast<u8>(text[length]) & 0xC0) == 0x80)
            --length;
        truncated = 1;
    }
    memcpy(destination, text.characters_without_null_termination(), length);
    destination[length] = '\0';
    return static_cast<u32>(length);
}

bool BrowserCore::start(cb_start const& options)
{
    m_options = options;
    m_hub_path = options.hub_path;
    for (u32 i = 0; i < options.argument_count; ++i)
        m_hub_arguments.append(options.arguments[i]);
    if (options.theme_path)
        m_theme_path = options.theme_path;
    else if (auto platform = default_theme_path(); platform.has_value())
        m_theme_path = platform.release_value();
    if (options.data_directory)
        m_data_directory = options.data_directory;
    else if (auto platform = default_data_directory(); platform.has_value())
        m_data_directory = platform.release_value();
    m_latency.open_log(options.latency_log);

    m_thread = Threading::Thread::construct("BrowserCore"sv, [this] { return run_core_thread(); });
    m_thread->start();

    MutexLocker locker(m_lock);
    while (!m_started && !m_start_failed)
        m_changed.wait();
    return m_started;
}

void BrowserCore::stop()
{
    post([](HubLink&) { Core::EventLoop::current().quit(0); });
    if (m_thread)
        (void)m_thread->join();
}

intptr_t BrowserCore::run_core_thread()
{
    Core::EventLoop event_loop;
    m_loop = Core::EventLoop::current_weak();
    m_stores = Stores::create(m_data_directory);
    m_stores->on_bookmarks_change = [this] { refresh_bookmarked(); };
    auto connected = connect_to_hub();
    {
        MutexLocker locker(m_lock);
        m_started = connected;
        m_start_failed = !connected;
        m_changed.broadcast();
    }
    if (!connected)
        return 1;
    return event_loop.exec();
}

bool BrowserCore::connect_to_hub()
{
    // What only the UI can tell (HubClient.ipc): CuBit's window has no GPU
    // presentation yet, no translator or spell checker, and no system menu bar.
    Hub::UIInfo info;
    info.interface_color_scheme = m_options.dark ? Web::CSS::PreferredColorScheme::Dark : Web::CSS::PreferredColorScheme::Light;
    info.supports_selection_clipboard = false;
    info.supports_system_menu_bar = false;
    info.supports_vertical_tabs = false;
    info.supports_private_browsing_windows = false;
    info.supports_client_side_window_decorations = false;
    info.reports_scroll_momentum = false;
    info.scrolls_elastically = false;
    info.scrollbar_track_press_jumps = true;
    IPC::MessageBuffer buffer;
    IPC::Encoder encoder { buffer };
    if (auto result = encoder.encode(info); result.is_error()) {
        warnln("cubit-browser: cannot encode the UI's description: {}", result.error());
        return false;
    }

    auto arguments = m_hub_arguments;
    arguments.append(ByteString::formatted("--ui-info={}", encode_hex(buffer.data().span())));
    auto transport = launch_hub(m_hub_path, arguments);
    if (transport.is_error()) {
        warnln("cubit-browser: cannot start the Hub {}: {}", m_hub_path, transport.error());
        report_hub_end();
        return false;
    }
    m_hub = adopt_ref(*new HubLink(transport.release_value(), *this));
    dbgln("cubit-browser: the Hub runs; asking it to initialize");
    auto state = m_hub->try_initialize();
    if (state.is_error()) {
        warnln("cubit-browser: the Hub did not answer initialize()");
        report_hub_end();
        m_hub = nullptr;
        return false;
    }
    dbgln("cubit-browser: the Hub answered initialize");
    m_hub->async_ui_did_start();
    m_stores->register_pages(*m_hub);
    return true;
}

void BrowserCore::refresh_bookmarked(Optional<u64> view_id)
{
    Vector<u64> changed;
    {
        MutexLocker locker(m_lock);
        for (auto& [id, tab] : m_tabs) {
            if (view_id.has_value() && *view_id != id)
                continue;
            auto url = URL::Parser::basic_parse(tab->url);
            auto bookmarked = url.has_value() && m_stores->is_bookmarked(*url);
            if (bookmarked != tab->bookmarked) {
                tab->bookmarked = bookmarked;
                changed.append(id);
            }
        }
    }
    for (auto id : changed)
        notify(CB_NOTICE_STATE, id);
}

void BrowserCore::toggle_bookmark(cb_tab id)
{
    post([this, id](HubLink&) {
        ByteString url_text;
        ByteString title;
        with_tab(id, [&](Tab& tab) {
            url_text = tab.url;
            title = tab.title;
        });
        auto url = URL::Parser::basic_parse(url_text);
        if (!url.has_value())
            return;
        Optional<String> name;
        if (!title.is_empty())
            name = MUST(String::from_byte_string(title));
        m_stores->toggle_bookmark(*url, move(name));
        refresh_bookmarked(id);
    });
}

void BrowserCore::post(Function<void(HubLink&)> work)
{
    auto loop = m_loop;
    if (!loop)
        return;
    auto strong = loop->take();
    if (!strong)
        return;
    strong->deferred_invoke([this, work = move(work)] {
        if (m_hub)
            work(*m_hub);
    });
}

void BrowserCore::wake()
{
    if (m_options.wake)
        m_options.wake(m_options.wake_context);
}

void BrowserCore::notify(cb_notice&& notice)
{
    {
        MutexLocker locker(m_lock);
        m_notices.enqueue(move(notice));
    }
    wake();
}

void BrowserCore::notify(cb_notice_kind kind, u64 view_id, StringView text, u32 flags)
{
    cb_notice notice {};
    notice.kind = kind;
    notice.tab = view_id;
    notice.flags = flags;
    set_notice_text(notice, text);
    notify(move(notice));
}

void BrowserCore::set_notice_text(cb_notice& notice, StringView text)
{
    u8 truncated = 0;
    notice.text_bytes = copy_text(notice.text, sizeof(notice.text), text, truncated);
    notice.text_truncated = truncated;
}

void BrowserCore::set_notice_detail(cb_notice& notice, StringView text)
{
    u8 truncated = 0;
    notice.detail_bytes = copy_text(notice.detail, sizeof(notice.detail), text, truncated);
    notice.detail_truncated = truncated;
}

void BrowserCore::hub_gone()
{
    notify(CB_NOTICE_HUB_GONE, CB_NO_TAB);
}

Core::AnonymousBuffer BrowserCore::system_theme() const
{
    if (m_theme_path.is_empty())
        return {};
    auto theme = Gfx::load_system_theme(m_theme_path);
    if (theme.is_error()) {
        warnln("cubit-browser: cannot load the page theme {}: {}", m_theme_path, theme.error());
        return {};
    }
    return theme.release_value();
}

void BrowserCore::add_tab(u64 view_id, Hub::ViewState const& state, Gfx::IntSize viewport)
{
    auto tab = make<Tab>();
    tab->view_id = view_id;
    tab->viewport = viewport;
    apply_state(*tab, state);
    MutexLocker locker(m_lock);
    m_tabs.set(view_id, move(tab));
}

void BrowserCore::apply_state(Tab& tab, Hub::ViewState const& state)
{
    tab.title = state.title.to_utf8().to_byte_string();
    tab.url = state.displayed_url.serialize().to_byte_string();
    tab.loading = state.is_loading;
    tab.can_go_back = state.can_navigate_back;
    tab.can_go_forward = state.can_navigate_forward;
    tab.crashed = state.crash_overlay_active;
    tab.background = state.page_background_color;
}

// A view the core makes itself: for a link the page opens in a new tab.
u64 BrowserCore::adopt_new_view(Gfx::IntSize viewport)
{
    auto response = m_hub->create_view({
        .is_private = WebView::IsPrivate::No,
        .device_pixel_ratio = device_pixel_ratio(),
        .maximum_frames_per_second = m_options.frames_per_second > 0 ? m_options.frames_per_second : DEFAULT_FRAMES_PER_SECOND,
        .display_id = {},
        .high_dynamic_range_headroom = {},
        .system_theme = system_theme(),
        .screen_rects = {},
        .owner_view_id = {},
        .websites_prefer_dark = m_options.dark != 0,
        .is_tab = true,
    });
    auto view_id = response.view_id();
    add_tab(view_id, response.take_state(), viewport);
    m_hub->async_view_set_presents_from_cpu_memory(view_id, true);
    m_hub->async_view_set_viewport(view_id, Web::DevicePixelSize { viewport.width(), viewport.height() }, device_pixel_ratio());
    return view_id;
}

static Optional<URL::URL> url_for_text(StringView text)
{
    if (text.is_empty())
        return URL::URL::about("blank"_string);
    Optional<WebView::SearchEngine> engine;
    for (auto const& candidate : WebView::builtin_search_engines()) {
        if (candidate.name == DEFAULT_SEARCH_ENGINE)
            engine = candidate;
    }
    return WebView::sanitize_url(text, engine, WebView::AppendTLD::No);
}

cb_tab BrowserCore::new_tab(StringView text, Gfx::IntSize viewport)
{
    auto url = url_for_text(text);
    if (!url.has_value())
        return CB_NO_TAB;
    m_default_viewport = viewport;

    // Made on the core's thread, which owns the connection; this thread
    // waits for the view's id.
    u64 result = CB_NO_TAB;
    bool done = false;
    post([&](HubLink& hub) {
        auto view_id = adopt_new_view(viewport);
        hub.async_view_set_system_visibility_state(view_id, Web::HTML::VisibilityState::Visible);
        hub.async_view_load(view_id, *url, Web::Bindings::NavigationHistoryBehavior::Auto);
        MutexLocker locker(m_lock);
        result = view_id;
        done = true;
        m_changed.broadcast();
    });
    MutexLocker locker(m_lock);
    while (!done && !m_start_failed)
        m_changed.wait();
    dbgln("cubit-browser: tab {} opened", result);
    return result;
}

void BrowserCore::load(cb_tab tab, StringView text)
{
    auto url = url_for_text(text);
    if (!url.has_value())
        return;
    dbgln("cubit-browser: tab {} loads {}", tab, url->serialize());
    post([tab, url = url.release_value()](HubLink& hub) {
        hub.async_view_load(tab, url, Web::Bindings::NavigationHistoryBehavior::Auto);
    });
}

void BrowserCore::resize(cb_tab tab, Gfx::IntSize size)
{
    {
        MutexLocker locker(m_lock);
        if (auto entry = m_tabs.get(tab); entry.has_value()) {
            (*entry)->viewport = size;
            (*entry)->needs_full_copy = true;
        }
        m_default_viewport = size;
    }
    post([this, tab, size](HubLink& hub) {
        hub.async_view_set_viewport(tab, Web::DevicePixelSize { size.width(), size.height() }, device_pixel_ratio());
    });
}

double BrowserCore::device_pixel_ratio()
{
    MutexLocker locker(m_lock);
    return m_device_pixel_ratio;
}

void BrowserCore::set_device_pixel_ratio(double ratio)
{
    if (!(ratio > 0))
        return;
    Vector<u64> tabs;
    {
        MutexLocker locker(m_lock);
        if (ratio == m_device_pixel_ratio)
            return;
        m_device_pixel_ratio = ratio;
        for (auto& [id, tab] : m_tabs) {
            tab->needs_full_copy = true;
            tabs.append(id);
        }
    }
    // Each page lays out again at the new ratio, in its current viewport.
    post([this, tabs = move(tabs), ratio](HubLink& hub) {
        for (auto id : tabs) {
            Gfx::IntSize viewport;
            with_tab(id, [&](Tab& tab) { viewport = tab.viewport; });
            hub.async_view_set_viewport(id, Web::DevicePixelSize { viewport.width(), viewport.height() }, ratio);
        }
    });
}

void BrowserCore::show(cb_tab shown, bool focused)
{
    Vector<u64> views;
    {
        MutexLocker locker(m_lock);
        for (auto& [view_id, tab] : m_tabs) {
            views.append(view_id);
            if (view_id == shown)
                tab->needs_full_copy = true;
        }
    }
    post([shown, focused, views = move(views)](HubLink& hub) {
        for (auto view_id : views) {
            auto visible = view_id == shown;
            hub.async_view_set_system_visibility_state(view_id, visible ? Web::HTML::VisibilityState::Visible : Web::HTML::VisibilityState::Hidden);
            hub.async_view_set_has_system_focus(view_id, visible && focused);
        }
        hub.async_active_view_changed(shown);
    });
}

void BrowserCore::close_tab(cb_tab tab)
{
    {
        MutexLocker locker(m_lock);
        m_tabs.remove(tab);
    }
    post([tab](HubLink& hub) { hub.async_destroy_view(tab); });
}

void BrowserCore::open_context_link(cb_tab tab)
{
    post([this, tab](HubLink& hub) {
        Optional<Web::HTML::PreparedNavigationDescriptor> link;
        with_tab(tab, [&](Tab& entry) { link = entry.context_link; });
        if (link.has_value())
            hub.async_view_open_navigation_in_new_tab(tab, *link, Web::HTML::ActivateTab::Yes);
    });
}

void BrowserCore::answer_dialog(cb_tab tab, bool accepted, StringView response)
{
    auto answer = Utf16String::from_utf8_with_replacement_character(response);
    post([this, tab, accepted, answer = move(answer)](HubLink& hub) {
        auto kind = m_dialogs.take(tab);
        if (!kind.has_value())
            return;
        switch (*kind) {
        case CB_DIALOG_ALERT:
            hub.async_view_alert_closed(tab);
            break;
        case CB_DIALOG_CONFIRM:
            hub.async_view_confirm_closed(tab, accepted);
            break;
        case CB_DIALOG_PROMPT:
            hub.async_view_prompt_closed(tab, accepted ? Optional<Utf16String> { answer } : Optional<Utf16String> {});
            break;
        }
    });
}

static Web::UIEvents::KeyModifier web_modifiers(u32 modifiers)
{
    u32 result = Web::UIEvents::Mod_None;
    if (modifiers & CB_MOD_SHIFT)
        result |= Web::UIEvents::Mod_Shift;
    if (modifiers & CB_MOD_CTRL)
        result |= Web::UIEvents::Mod_Ctrl;
    if (modifiers & CB_MOD_ALT)
        result |= Web::UIEvents::Mod_Alt;
    if (modifiers & CB_MOD_SUPER)
        result |= Web::UIEvents::Mod_Super;
    return static_cast<Web::UIEvents::KeyModifier>(result);
}

static Web::UIEvents::MouseButton web_buttons(u32 buttons)
{
    u32 result = Web::UIEvents::MouseButton::None;
    if (buttons & CB_BUTTON_PRIMARY)
        result |= Web::UIEvents::MouseButton::Primary;
    if (buttons & CB_BUTTON_SECONDARY)
        result |= Web::UIEvents::MouseButton::Secondary;
    if (buttons & CB_BUTTON_MIDDLE)
        result |= Web::UIEvents::MouseButton::Middle;
    return static_cast<Web::UIEvents::MouseButton>(result);
}

void BrowserCore::key(cb_tab tab, cb_key const& key)
{
    auto input_id = next_input_id();
    auto mapping = key_for_scancode(key.scancode);
    auto modifiers = web_modifiers(key.modifiers);
    if (mapping.keypad)
        modifiers = static_cast<Web::UIEvents::KeyModifier>(modifiers | Web::UIEvents::Mod_Keypad);
    auto down = key.action == CB_KEY_DOWN;
    // Enter types a line feed, as Qt's UI sends it.
    auto code_point = mapping.code == Web::UIEvents::KeyCode::Key_Return ? '\n' : key.code_point;
    // Followed (key presses): held from now, before the core thread sends it.
    if (down)
        m_latency.expect(input_id, key.tag, now_us());
    post([this, tab, input_id, mapping, modifiers, down, code_point, key](HubLink& hub) {
        Web::KeyEvent event {
            .type = down ? Web::KeyEvent::Type::KeyDown : Web::KeyEvent::Type::KeyUp,
            .key = mapping.code,
            .modifiers = modifiers,
            .code_point = code_point,
            .repeat = key.repeat != 0,
            .should_insert_text = down && code_point != 0,
        };
        hub.async_view_enqueue_key_event(tab, input_id, event);
        if (down)
            m_latency.sent(input_id, tab, Latency::Kind::Key, key.stamp_us, now_us());
    });
}

void BrowserCore::pointer(cb_tab tab, cb_pointer const& pointer)
{
    auto input_id = next_input_id();
    // Followed (presses and wheel notches): held from now.
    if (pointer.action == CB_POINTER_DOWN || pointer.action == CB_POINTER_WHEEL)
        m_latency.expect(input_id, pointer.tag, now_us());
    post([this, tab, input_id, pointer](HubLink& hub) {
        Web::MouseEvent::Type type = Web::MouseEvent::Type::MouseMove;
        switch (pointer.action) {
        case CB_POINTER_DOWN:
            type = Web::MouseEvent::Type::MouseDown;
            break;
        case CB_POINTER_UP:
            type = Web::MouseEvent::Type::MouseUp;
            break;
        case CB_POINTER_LEAVE:
            type = Web::MouseEvent::Type::MouseLeave;
            break;
        case CB_POINTER_WHEEL:
            type = Web::MouseEvent::Type::MouseWheel;
            break;
        default:
            break;
        }
        Web::DevicePixelPoint position { pointer.x, pointer.y };
        Web::MouseEvent event {
            .type = type,
            .position = position,
            .screen_position = position,
            .button = web_buttons(pointer.button),
            .buttons = web_buttons(pointer.buttons),
            .modifiers = web_modifiers(pointer.modifiers),
            .click_count = static_cast<int>(pointer.click_count),
        };
        if (type == Web::MouseEvent::Type::MouseWheel) {
            // Positive notches scroll toward the top: a negative delta.
            event.wheel_delta_y = -pointer.wheel_notches * PIXELS_PER_NOTCH;
            event.wheel_tick_120ths_y = -pointer.wheel_notches * TICK_120THS_PER_NOTCH;
            event.wheel_delta_precision = Web::WheelDeltaPrecision::Discrete;
        }
        hub.async_view_enqueue_mouse_event(tab, input_id, event);
        if (type == Web::MouseEvent::Type::MouseWheel)
            m_latency.sent(input_id, tab, Latency::Kind::Wheel, pointer.stamp_us, now_us());
        else if (type == Web::MouseEvent::Type::MouseDown)
            m_latency.sent(input_id, tab, Latency::Kind::Button, pointer.stamp_us, now_us());
    });
}

void BrowserCore::commit_text(cb_tab tab, StringView text, u64 stamp_us)
{
    auto input_id = next_input_id();
    auto utf16 = Utf16String::from_utf8_with_replacement_character(text);
    post([this, tab, input_id, utf16 = move(utf16), stamp_us](HubLink& hub) {
        hub.async_view_commit_text_from_input_method(tab, utf16, 0, 0);
        // A commit has no completion of its own: the frame after it shows it.
        m_latency.sent(input_id, tab, Latency::Kind::Wheel, stamp_us, now_us());
    });
}

void BrowserCore::release_backing_store(u64 page_id, i32 bitmap_id)
{
    if (bitmap_id < 0 || !m_hub)
        return;
    m_hub->async_release_backing_store(page_id, bitmap_id);
}

void BrowserCore::frame_arrived(Tab& tab, Gfx::IntRect damage)
{
    if (tab.has_damage)
        tab.damage = tab.damage.united(damage);
    else
        tab.damage = damage;
    tab.has_damage = true;
    ++tab.frames;
    m_latency.frame(tab.view_id, now_us());
}

void BrowserCore::input_handled(u64 input_id)
{
    m_latency.handled(input_id, now_us());
}

bool BrowserCore::next_notice(cb_notice& notice)
{
    MutexLocker locker(m_lock);
    if (m_notices.is_empty())
        return false;
    notice = m_notices.dequeue();
    return true;
}

bool BrowserCore::tab_state(cb_tab id, cb_tab_state& state)
{
    MutexLocker locker(m_lock);
    auto entry = m_tabs.get(id);
    if (!entry.has_value())
        return false;
    auto& tab = **entry;
    state.tab = id;
    state.loading = tab.loading;
    state.can_go_back = tab.can_go_back;
    state.can_go_forward = tab.can_go_forward;
    state.crashed = tab.crashed;
    state.bookmarked = tab.bookmarked;
    state.cursor = tab.cursor;
    state.background = tab.background.value() & RGB_MASK;
    state.frames = tab.frames;
    state.title_bytes = copy_text(state.title, sizeof(state.title), tab.title, state.title_truncated);
    state.url_bytes = copy_text(state.url, sizeof(state.url), tab.url, state.url_truncated);
    state.hover_bytes = copy_text(state.hover, sizeof(state.hover), tab.hover, state.hover_truncated);
    return true;
}

bool BrowserCore::frame_damage(cb_tab id, Gfx::IntSize area, cb_rect& damage)
{
    damage = {};
    MutexLocker locker(m_lock);
    auto entry = m_tabs.get(id);
    if (!entry.has_value() || area.is_empty())
        return false;
    auto& tab = **entry;
    Gfx::IntRect bounds { {}, area };
    Gfx::IntRect region;
    if (tab.needs_full_copy)
        region = bounds;
    else if (tab.has_damage)
        region = tab.damage.intersected(bounds);
    if (region.is_empty())
        return false;
    damage = { region.x(), region.y(), region.width(), region.height() };
    return true;
}

bool BrowserCore::copy_frame(cb_tab id, u32* destination, int pitch_bytes, Gfx::IntSize area, cb_rect const& wanted)
{
    MutexLocker locker(m_lock);
    auto entry = m_tabs.get(id);
    if (!entry.has_value() || area.is_empty())
        return false;
    auto& tab = **entry;
    Gfx::IntRect bounds { {}, area };
    auto region = Gfx::IntRect { wanted.x, wanted.y, wanted.w, wanted.h }.intersected(bounds);
    if (region.is_empty())
        return false;
    // What this copy covers is shown; damage it does not cover stays.
    if (tab.needs_full_copy) {
        if (region == bounds)
            tab.needs_full_copy = false;
    } else if (tab.has_damage && region.contains(tab.damage.intersected(bounds))) {
        tab.has_damage = false;
        tab.damage = {};
    }

    // The front frame, as far as the Compositor painted it.
    RefPtr<Gfx::Bitmap> bitmap;
    Gfx::IntSize painted;
    if (auto frame = tab.stores.displayed_frame(); frame.has_value() && frame->shared_image_buffer) {
        bitmap = frame->shared_image_buffer->bitmap_if_present();
        if (bitmap)
            painted = frame->size.width() <= bitmap->width() && frame->size.height() <= bitmap->height() ? frame->size : bitmap->size();
    }
    auto background = tab.background.value() & RGB_MASK;
    auto pitch = static_cast<size_t>(pitch_bytes) / BYTES_PER_PIXEL;
    if (bitmap
        && region.left() == 0
        && region.right() == area.width()
        && region.right() == painted.width()
        && region.bottom() <= painted.height()
        && static_cast<size_t>(bitmap->pitch()) == static_cast<size_t>(pitch_bytes)) {
        memcpy(destination + static_cast<size_t>(region.top()) * pitch,
            bitmap->scanline(region.top()),
            static_cast<size_t>(region.height()) * static_cast<size_t>(pitch_bytes));
    } else {
        for (int y = region.top(); y < region.bottom(); ++y) {
            auto* row = destination + static_cast<size_t>(y) * pitch;
            int x = region.left();
            if (bitmap && y < painted.height()) {
                auto end = min(region.right(), painted.width());
                if (end > x) {
                    static_assert(sizeof(*bitmap->scanline(y)) == BYTES_PER_PIXEL);
                    memcpy(row + x, bitmap->scanline(y) + x, static_cast<size_t>(end - x) * BYTES_PER_PIXEL);
                    x = end;
                }
            }
            for (; x < region.right(); ++x)
                row[x] = background;
        }
    }
    tab.last_copy_pixels += static_cast<u64>(region.width()) * static_cast<u64>(region.height());
    tab.area_pixels = static_cast<u64>(area.width()) * static_cast<u64>(area.height());
    m_latency.copied(id, now_us());
    return true;
}

void BrowserCore::presented(cb_tab id, u64 stamp_us)
{
    u64 copied = 0, area = 0;
    {
        MutexLocker locker(m_lock);
        if (auto entry = m_tabs.get(id); entry.has_value()) {
            copied = exchange((*entry)->last_copy_pixels, 0);
            area = (*entry)->area_pixels;
        }
    }
    if (copied != 0)
        m_latency.presented(id, stamp_us, copied, area);
}

void BrowserCore::latency(cb_latency_report& report)
{
    m_latency.report(report);
}

u64 BrowserCore::unsettled_input()
{
    return m_latency.first_unsettled(now_us());
}

}

using CuBitBrowser::BrowserCore;

extern "C" {

// The first tab's address, copied into into (its length; 0: none): the
// platform's (default_start_url), if it is an http, https, file or data
// address that fits, else none (about:blank). A refused one is
// said on standard error. A file: address opens only inside a place the
// window holds; nothing is granted for it.
size_t cubit_browser_start_url(char* into, size_t maximum)
{
    auto wanted = CuBitBrowser::default_start_url();
    if (!wanted.has_value() || !into)
        return 0;
    auto url = URL::Parser::basic_parse(*wanted);
    bool const allowed = url.has_value() && !wanted->contains('\\')
        && (url->scheme() == "http"sv || url->scheme() == "https"sv || url->scheme() == "file"sv || url->scheme() == "data"sv);
    if (!allowed) {
        warnln("cubit-browser: start_url refused (only http, https, file and data addresses): {}", *wanted);
        return 0;
    }
    if (wanted->length() > maximum) {
        warnln("cubit-browser: start_url refused (longer than {} bytes)", maximum);
        return 0;
    }
    dbgln("cubit-browser: start_url {}", *wanted);
    memcpy(into, wanted->characters(), wanted->length());
    return wanted->length();
}

// Whether tab's page has had a frame of its own (not the page before it,
// still shown while the next one loads).
int cubit_browser_page_frame_current(cb_tab tab)
{
    bool current = false;
    CuBitBrowser::BrowserCore::the().with_tab(tab, [&](CuBitBrowser::Tab& entry) {
        current = !entry.url.is_empty() && entry.url == entry.frame_noted_url;
    });
    return current ? 1 : 0;
}

void cubit_browser_note(char const* text)
{
    if (text)
        warnln("{}", StringView { text, strlen(text) });
}

int cubit_browser_start(cb_start const* options)
{
    return options && BrowserCore::the().start(*options) ? 1 : 0;
}

void cubit_browser_stop(void)
{
    BrowserCore::the().stop();
}

uint64_t cubit_browser_now_us(void)
{
    return CuBitBrowser::now_us();
}

cb_tab cubit_browser_new_tab(char const* text, uint32_t text_bytes, int32_t width, int32_t height)
{
    return BrowserCore::the().new_tab({ text, text_bytes }, { width, height });
}

void cubit_browser_close_tab(cb_tab tab)
{
    BrowserCore::the().close_tab(tab);
}

void cubit_browser_load(cb_tab tab, char const* text, uint32_t text_bytes)
{
    BrowserCore::the().load(tab, { text, text_bytes });
}

void cubit_browser_go_back(cb_tab tab)
{
    BrowserCore::the().post([tab](auto& hub) { hub.async_view_traverse_the_history_by_delta(tab, -1); });
}

void cubit_browser_go_forward(cb_tab tab)
{
    BrowserCore::the().post([tab](auto& hub) { hub.async_view_traverse_the_history_by_delta(tab, 1); });
}

void cubit_browser_reload(cb_tab tab)
{
    BrowserCore::the().post([tab](auto& hub) { hub.async_view_reload(tab, WebView::BypassCache::No); });
}

void cubit_browser_stop_loading(cb_tab tab)
{
    BrowserCore::the().post([tab](auto& hub) { hub.async_view_stop_loading(tab); });
}

void cubit_browser_zoom(cb_tab tab, int32_t steps)
{
    BrowserCore::the().post([tab, steps](auto& hub) {
        if (steps == 0)
            hub.async_view_reset_zoom(tab);
        for (int32_t i = 0; i < steps; ++i)
            hub.async_view_zoom_in(tab);
        for (int32_t i = 0; i > steps; --i)
            hub.async_view_zoom_out(tab);
    });
}

void cubit_browser_toggle_bookmark(cb_tab tab)
{
    BrowserCore::the().toggle_bookmark(tab);
}

void cubit_browser_set_device_pixel_ratio(double ratio)
{
    BrowserCore::the().set_device_pixel_ratio(ratio);
}

void cubit_browser_show(cb_tab tab, int32_t focused)
{
    BrowserCore::the().show(tab, focused != 0);
}

void cubit_browser_resize(cb_tab tab, int32_t width, int32_t height)
{
    BrowserCore::the().resize(tab, { width, height });
}

void cubit_browser_key(cb_tab tab, cb_key const* key)
{
    BrowserCore::the().key(tab, *key);
}

void cubit_browser_pointer(cb_tab tab, cb_pointer const* pointer)
{
    BrowserCore::the().pointer(tab, *pointer);
}

void cubit_browser_commit_text(cb_tab tab, char const* text, uint32_t text_bytes, uint64_t stamp_us)
{
    BrowserCore::the().commit_text(tab, { text, text_bytes }, stamp_us);
}

void cubit_browser_copy_selection(cb_tab tab)
{
    BrowserCore::the().post([tab](auto& hub) { hub.async_view_request_selected_text(tab, tab); });
}

void cubit_browser_cut_selection(cb_tab tab)
{
    BrowserCore::the().post([tab](auto& hub) { hub.async_view_cut_selection(tab); });
}

void cubit_browser_undo(cb_tab tab)
{
    BrowserCore::the().post([tab](auto& hub) { hub.async_view_undo(tab); });
}

void cubit_browser_redo(cb_tab tab)
{
    BrowserCore::the().post([tab](auto& hub) { hub.async_view_redo(tab); });
}

void cubit_browser_paste(cb_tab tab)
{
    BrowserCore::the().post([tab](auto& hub) { hub.async_view_paste(tab, Web::Clipboard::PasteMode::PlainTextOnly); });
}

void cubit_browser_select_all(cb_tab tab)
{
    BrowserCore::the().post([tab](auto& hub) { hub.async_view_select_all(tab); });
}

void cubit_browser_open_context_link(cb_tab tab)
{
    BrowserCore::the().open_context_link(tab);
}

void cubit_browser_answer_clipboard(uint64_t request, char const* text, uint32_t text_bytes)
{
    ByteString copy { text, text_bytes };
    BrowserCore::the().post([request, copy = move(copy)](auto& hub) { hub.answer_clipboard(request, copy); });
}

void cubit_browser_answer_dialog(cb_tab tab, int32_t accepted)
{
    BrowserCore::the().answer_dialog(tab, accepted != 0);
}

void cubit_browser_answer_prompt(cb_tab tab, int32_t accepted, char const* text, uint32_t text_bytes)
{
    BrowserCore::the().answer_dialog(tab, accepted != 0, { text, text_bytes });
}

int cubit_browser_next_notice(cb_notice* notice)
{
    return BrowserCore::the().next_notice(*notice) ? 1 : 0;
}

int cubit_browser_tab_state(cb_tab tab, cb_tab_state* state)
{
    return BrowserCore::the().tab_state(tab, *state) ? 1 : 0;
}

int cubit_browser_frame_damage(cb_tab tab, int32_t width, int32_t height, cb_rect* damage)
{
    return BrowserCore::the().frame_damage(tab, { width, height }, *damage) ? 1 : 0;
}

int cubit_browser_copy_frame(cb_tab tab, uint32_t* destination, int32_t pitch_bytes, int32_t width, int32_t height,
    cb_rect const* region)
{
    return BrowserCore::the().copy_frame(tab, destination, pitch_bytes, { width, height }, *region) ? 1 : 0;
}

void cubit_browser_presented(cb_tab tab, uint64_t now_us)
{
    BrowserCore::the().presented(tab, now_us);
}

uint64_t cubit_browser_unsettled_input(void)
{
    return BrowserCore::the().unsettled_input();
}

void cubit_browser_latency(cb_latency_report* report)
{
    BrowserCore::the().latency(*report);
}
}
