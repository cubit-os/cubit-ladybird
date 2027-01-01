/*
 * Copyright (C) 2026 Jon Andrew
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <LibGfx/Cursor.h>
#include <LibGfx/ImageFormats/PNGWriter.h>
#include <LibGfx/ShareableBitmap.h>
#include <LibURL/Parser.h>

#include "BrowserCore.h"
#include "HubLaunch.h"
#include "HubLink.h"

namespace CuBitBrowser {

HubLink::HubLink(NonnullOwnPtr<IPC::Transport> transport, BrowserCore& core)
    : IPC::ConnectionToServer<HubClientEndpoint, HubServerEndpoint>(*this, move(transport))
    , m_core(core)
{
}

void HubLink::die()
{
    // The window has nothing to show without the Hub, and says so.
    report_hub_end();
    m_core.hub_gone();
}

void HubLink::view_install_backing_stores(u64 view_id, u64 page_id, Vector<i32> bitmap_ids, Vector<Gfx::SharedImage> backing_stores)
{
    auto front = bitmap_ids.is_empty() ? -1 : bitmap_ids.first();
    bool installed = false;
    m_core.with_tab(view_id, [&](Tab& tab) {
        if (auto result = tab.stores.install(move(bitmap_ids), move(backing_stores)); result.is_error()) {
            warnln("cubit-browser: cannot install the backing stores of page {}: {}", page_id, result.error());
            return;
        }
        tab.page_id = page_id;
        tab.needs_full_copy = true;
        installed = true;
    });
    // One refused, or for a tab that is gone: its front goes straight back.
    if (!installed)
        m_core.release_backing_store(page_id, front);
}

void HubLink::view_add_backing_stores(u64 view_id, Vector<i32> bitmap_ids, Vector<Gfx::SharedImage> backing_stores)
{
    m_core.with_tab(view_id, [&](Tab& tab) {
        if (auto result = tab.stores.add(move(bitmap_ids), move(backing_stores)); result.is_error())
            warnln("cubit-browser: cannot add backing stores to view {}: {}", view_id, result.error());
    });
}

void HubLink::view_retire_backing_stores(u64 view_id, Vector<i32> bitmap_ids)
{
    m_core.with_tab(view_id, [&](Tab& tab) { tab.stores.retire(bitmap_ids); });
}

void HubLink::view_present_backing_store(u64 view_id, u64 page_id, i32 bitmap_id, Gfx::IntSize size, double device_pixel_ratio)
{
    // The backing store this frame replaces goes back to the Compositor to
    // paint into. The window's copy reads under the same lock, so it never
    // reads a store the Compositor has back.
    i32 to_release = bitmap_id;
    m_core.with_tab(view_id, [&](Tab& tab) {
        to_release = tab.stores.present(bitmap_id, size, device_pixel_ratio).bitmap_id_to_release;
        // Whether or not the window can show it (Desktop may not be
        // presenting): the page's frame is here.
        if (tab.url != tab.frame_noted_url) {
            tab.frame_noted_url = tab.url;
            dbgln("cubit-browser: tab {} has a page frame of {} ({}x{})", view_id, tab.url, size.width(), size.height());
        }
    });
    m_core.release_backing_store(page_id, to_release);
}

void HubLink::view_accept_presented_backing_store(u64 view_id, i32, Gfx::IntRect damage_rect)
{
    m_core.with_tab(view_id, [&](Tab& tab) { m_core.frame_arrived(tab, damage_rect); });
    m_core.notify(CB_NOTICE_FRAME, view_id);
}

void HubLink::view_keep_front_backing_store_as_backup(u64 view_id)
{
    m_core.with_tab(view_id, [&](Tab& tab) { tab.stores.keep_front_as_backup(); });
}

void HubLink::view_clear_backup_backing_store(u64 view_id)
{
    m_core.with_tab(view_id, [&](Tab& tab) { tab.stores.clear_backup(); });
}

void HubLink::view_clear_backing_stores(u64 view_id)
{
    m_core.with_tab(view_id, [&](Tab& tab) {
        tab.stores.clear();
        tab.needs_full_copy = true;
    });
}

void HubLink::view_state_changed(u64 view_id, Hub::ViewState state)
{
    m_core.with_tab(view_id, [&](Tab& tab) { m_core.apply_state(tab, state); });
    m_core.notify(CB_NOTICE_STATE, view_id);
}

void HubLink::view_title_change(u64 view_id, Utf16String title)
{
    m_core.with_tab(view_id, [&](Tab& tab) { tab.title = title.to_utf8().to_byte_string(); });
    m_core.notify(CB_NOTICE_STATE, view_id);
}

void HubLink::view_url_change(u64 view_id, URL::URL url)
{
    m_core.with_tab(view_id, [&](Tab& tab) { tab.url = url.serialize().to_byte_string(); });
    m_core.notify(CB_NOTICE_STATE, view_id);
    m_core.refresh_bookmarked(view_id);
}

void HubLink::view_visited_page(u64, URL::URL url, Optional<String> title, WebView::HistoryVisitTransition transition)
{
    // The window has no private tabs: every visit is history.
    m_core.stores().visited(url, title, transition);
}

void HubLink::view_visited_page_title_change(u64, URL::URL url, String title)
{
    m_core.stores().visited_title(url, title);
}

void HubLink::view_favicon_change(u64 view_id, Optional<Gfx::ShareableBitmap> favicon, Optional<URL::URL> icon_url, Vector<URL::URL> redirect_sources)
{
    if (!favicon.has_value() || !favicon->is_valid())
        return;
    ByteString url_text;
    m_core.with_tab(view_id, [&](Tab& tab) { url_text = tab.url; });
    auto url = URL::Parser::basic_parse(url_text);
    auto png = Gfx::PNGWriter::encode(*favicon->bitmap());
    if (!url.has_value() || png.is_error())
        return;
    m_core.stores().favicon(*url, png.release_value(), icon_url, redirect_sources.span());
}

void HubLink::web_ui_opened(u64 web_ui_id, String host, WebView::IsPrivate)
{
    m_core.stores().page_opened(*this, web_ui_id, host);
}

void HubLink::web_ui_message(u64 web_ui_id, String name, JsonValue data)
{
    m_core.stores().page_message(web_ui_id, name, data);
}

void HubLink::web_ui_closed(u64 web_ui_id)
{
    m_core.stores().page_closed(web_ui_id);
}

void HubLink::view_loading_state_change(u64 view_id, bool is_loading)
{
    m_core.with_tab(view_id, [&](Tab& tab) { tab.loading = is_loading; });
    m_core.notify(CB_NOTICE_STATE, view_id);
}

void HubLink::view_load_finish(u64 view_id, URL::URL url)
{
    m_core.with_tab(view_id, [&](Tab& tab) {
        tab.loading = false;
        tab.url = url.serialize().to_byte_string();
    });
    m_core.notify(CB_NOTICE_STATE, view_id);
}

void HubLink::view_link_hover(u64 view_id, URL::URL url)
{
    m_core.with_tab(view_id, [&](Tab& tab) { tab.hover = url.serialize().to_byte_string(); });
    m_core.notify(CB_NOTICE_STATE, view_id);
}

void HubLink::view_link_unhover(u64 view_id)
{
    m_core.with_tab(view_id, [&](Tab& tab) { tab.hover = {}; });
    m_core.notify(CB_NOTICE_STATE, view_id);
}

static cb_cursor cursor_for(Gfx::Cursor const& cursor)
{
    // An image cursor shows as the arrow: the desktop draws only its own.
    if (!cursor.has<Gfx::StandardCursor>())
        return CB_CURSOR_DEFAULT;
    switch (cursor.get<Gfx::StandardCursor>()) {
    case Gfx::StandardCursor::Hidden:
        return CB_CURSOR_HIDDEN;
    case Gfx::StandardCursor::IBeam:
        return CB_CURSOR_TEXT;
    case Gfx::StandardCursor::Hand:
        return CB_CURSOR_LINK;
    case Gfx::StandardCursor::ResizeHorizontal:
    case Gfx::StandardCursor::ResizeColumn:
        return CB_CURSOR_RESIZE_HORIZONTAL;
    case Gfx::StandardCursor::ResizeVertical:
    case Gfx::StandardCursor::ResizeRow:
        return CB_CURSOR_RESIZE_VERTICAL;
    case Gfx::StandardCursor::ResizeDiagonalTLBR:
    case Gfx::StandardCursor::ResizeDiagonalBLTR:
        return CB_CURSOR_RESIZE_DIAGONAL;
    default:
        return CB_CURSOR_DEFAULT;
    }
}

void HubLink::view_cursor_change(u64 view_id, Gfx::Cursor cursor)
{
    m_core.with_tab(view_id, [&](Tab& tab) { tab.cursor = cursor_for(cursor); });
    m_core.notify(CB_NOTICE_STATE, view_id);
}

void HubLink::view_page_background_color_change(u64 view_id, Gfx::Color color)
{
    m_core.with_tab(view_id, [&](Tab& tab) { tab.background = color; });
}

void HubLink::view_web_content_crashed(u64 view_id, WebView::ViewImplementation::WebContentCrashReason)
{
    m_core.with_tab(view_id, [&](Tab& tab) { tab.crashed = true; });
    m_core.notify(CB_NOTICE_STATE, view_id);
}

void HubLink::view_finish_handling_key_event(u64 view_id, u64 input_id, Web::KeyEvent event)
{
    m_core.input_handled(input_id);
    // The page left the key alone: the window's shortcuts may take it.
    if (event.type != Web::KeyEvent::Type::KeyDown)
        return;
    cb_notice notice {};
    notice.kind = CB_NOTICE_UNHANDLED_KEY;
    notice.tab = view_id;
    notice.request = input_id;
    m_core.notify(move(notice));
}

void HubLink::view_finish_handling_mouse_event(u64, u64 input_id, Web::MouseEvent, Web::EventResult)
{
    m_core.input_handled(input_id);
}

void HubLink::view_release_input(u64, u64 input_id)
{
    m_core.input_handled(input_id);
}

void HubLink::view_request_context_menu(u64 view_id, WebView::ContextMenuRequest request)
{
    u32 flags = 0;
    ByteString link;
    if (request.link_url.has_value()) {
        flags |= CB_CONTEXT_LINK;
        link = request.link_url->serialize().to_byte_string();
    }
    if (request.kind == WebView::ContextMenuKind::Image)
        flags |= CB_CONTEXT_IMAGE;
    if (request.is_editable)
        flags |= CB_CONTEXT_EDITABLE;
    if (request.selected_text.has_value() && !request.selected_text->is_empty())
        flags |= CB_CONTEXT_SELECTION;
    m_core.with_tab(view_id, [&](Tab& tab) { tab.context_link = move(request.link_url); });

    // The link, if any, is the notice's text.
    cb_notice notice {};
    notice.kind = CB_NOTICE_CONTEXT_MENU;
    notice.tab = view_id;
    notice.flags = flags;
    notice.x = request.widget_position.x();
    notice.y = request.widget_position.y();
    BrowserCore::set_notice_text(notice, link);
    m_core.notify(move(notice));
}

void HubLink::app_set_clipboard_text(String text, WebView::Application::ClipboardType type)
{
    if (type != WebView::Application::ClipboardType::Text)
        return;
    m_core.notify(CB_NOTICE_CLIPBOARD_WRITE, CB_NO_TAB, text.bytes_as_string_view());
}

void HubLink::app_read_clipboard_text(WebView::Application::ClipboardType type, IPC::Reply<Utf16String> reply)
{
    if (type != WebView::Application::ClipboardType::Text) {
        reply(Utf16String {});
        return;
    }
    auto request_id = ++m_next_clipboard_request_id;
    m_text_reads.set(request_id, move(reply));
    cb_notice notice {};
    notice.kind = CB_NOTICE_CLIPBOARD_READ;
    notice.request = request_id;
    m_core.notify(move(notice));
}

void HubLink::app_read_clipboard_item(IPC::Reply<Web::Clipboard::SystemClipboardItem> reply)
{
    // A paste: the window answers with the text it holds for the chord.
    auto request_id = ++m_next_clipboard_request_id;
    m_item_reads.set(request_id, move(reply));
    cb_notice notice {};
    notice.kind = CB_NOTICE_CLIPBOARD_READ;
    notice.request = request_id;
    m_core.notify(move(notice));
}

void HubLink::answer_clipboard(u64 request_id, StringView text)
{
    if (auto reply = m_text_reads.take(request_id); reply.has_value()) {
        (*reply)(Utf16String::from_utf8_with_replacement_character(text));
        return;
    }
    if (auto reply = m_item_reads.take(request_id); reply.has_value()) {
        Web::Clipboard::SystemClipboardItem item;
        if (!text.is_empty())
            item.system_clipboard_representations.append({ .name = "text/plain"_string, .data = ByteString { text } });
        (*reply)(move(item));
    }
}

void HubLink::answer_dialog(u64 view_id, bool accepted, Utf16String response)
{
    if (auto reply = m_alert_replies.take(view_id); reply.has_value()) {
        (*reply)();
        return;
    }
    if (auto reply = m_confirm_replies.take(view_id); reply.has_value()) {
        (*reply)(accepted);
        return;
    }
    if (auto reply = m_prompt_replies.take(view_id); reply.has_value()) {
        (*reply)(accepted ? Optional<Utf16String> { move(response) } : Optional<Utf16String> {});
    }
}

void HubLink::view_request_alert(u64 view_id, URL::Origin, Utf16String message, IPC::Reply<> reply)
{
    m_alert_replies.set(view_id, move(reply));
    m_core.note_dialog(view_id, CB_DIALOG_ALERT);
    auto text = message.to_utf8();
    m_core.notify(CB_NOTICE_DIALOG, view_id, text.bytes_as_string_view(), CB_DIALOG_ALERT);
}

void HubLink::view_request_confirm(u64 view_id, URL::Origin, Utf16String message, IPC::Reply<bool> reply)
{
    m_confirm_replies.set(view_id, move(reply));
    m_core.note_dialog(view_id, CB_DIALOG_CONFIRM);
    auto text = message.to_utf8();
    m_core.notify(CB_NOTICE_DIALOG, view_id, text.bytes_as_string_view(), CB_DIALOG_CONFIRM);
}

void HubLink::view_request_prompt(u64 view_id, URL::Origin, Utf16String message, Utf16String default_value, IPC::Reply<Optional<Utf16String>> reply)
{
    m_prompt_replies.set(view_id, move(reply));
    m_core.note_dialog(view_id, CB_DIALOG_PROMPT);
    auto text = message.to_utf8();
    auto answer = default_value.to_utf8();
    cb_notice notice {};
    notice.kind = CB_NOTICE_DIALOG;
    notice.tab = view_id;
    notice.flags = CB_DIALOG_PROMPT;
    BrowserCore::set_notice_text(notice, text.bytes_as_string_view());
    BrowserCore::set_notice_detail(notice, answer.bytes_as_string_view());
    m_core.notify(move(notice));
}

void HubLink::app_open_new_tab(Vector<URL::URL> urls)
{
    for (auto const& url : urls)
        m_core.notify(CB_NOTICE_OPEN_TAB, CB_NO_TAB, url.serialize().bytes_as_string_view(), CB_OPEN_ACTIVATE);
}

void HubLink::app_open_urls_in_new_tabs(Vector<URL::URL> urls)
{
    app_open_new_tab(move(urls));
}

void HubLink::app_open_url_in_new_tab(URL::URL url, Web::HTML::ActivateTab activate_tab, Optional<u64>, WebView::IsPrivate)
{
    m_core.notify(CB_NOTICE_OPEN_TAB, CB_NO_TAB, url.serialize().bytes_as_string_view(),
        activate_tab == Web::HTML::ActivateTab::Yes ? CB_OPEN_ACTIVATE : 0);
}

void HubLink::app_open_view_in_new_tab(u64 view_id, Optional<u64>, WebView::IsPrivate, Web::HTML::ActivateTab activate_tab)
{
    // The Hub made the view already (a link opened in a new tab).
    auto state = view_description(view_id);
    m_core.add_tab(view_id, state, m_core.default_viewport());
    async_view_set_presents_from_cpu_memory(view_id, true);
    auto viewport = m_core.default_viewport();
    async_view_set_viewport(view_id, Web::DevicePixelSize { viewport.width(), viewport.height() }, 1.0);
    m_core.notify(CB_NOTICE_ADOPT_TAB, view_id, {}, activate_tab == Web::HTML::ActivateTab::Yes ? CB_OPEN_ACTIVATE : 0);
}

void HubLink::app_open_navigation_in_new_tab(Web::HTML::PreparedNavigationDescriptor navigation, Web::HTML::ActivateTab activate_tab, Optional<u64>, WebView::IsPrivate)
{
    auto view_id = m_core.adopt_new_view(m_core.default_viewport());
    async_view_load_held_navigation(view_id, navigation.navigation_id);
    m_core.notify(CB_NOTICE_ADOPT_TAB, view_id, {}, activate_tab == Web::HTML::ActivateTab::Yes ? CB_OPEN_ACTIVATE : 0);
}

void HubLink::view_open_new_view(u64, u64 new_view_id, Hub::ViewState new_view_state, Web::HTML::ActivateTab activate_tab, Web::HTML::WebViewHints)
{
    // A page's window.open(): a tab, as popups are shown on CuBit for now.
    m_core.add_tab(new_view_id, new_view_state, m_core.default_viewport());
    async_view_set_presents_from_cpu_memory(new_view_id, true);
    auto viewport = m_core.default_viewport();
    async_view_set_viewport(new_view_id, Web::DevicePixelSize { viewport.width(), viewport.height() }, 1.0);
    m_core.notify(CB_NOTICE_ADOPT_TAB, new_view_id, {}, activate_tab == Web::HTML::ActivateTab::Yes ? CB_OPEN_ACTIVATE : 0);
}

void HubLink::view_close(u64 view_id)
{
    m_core.notify(CB_NOTICE_CLOSE_TAB, view_id);
}

void HubLink::view_activate_tab(u64 view_id)
{
    m_core.notify(CB_NOTICE_ACTIVATE_TAB, view_id);
}

}
