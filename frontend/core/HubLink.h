/*
 * The browser window's connection to Ladybird's Hub: the UI end of
 * Services/Hub/HubServer.ipc and HubClient.ipc. It lives on the core's
 * thread (BrowserCore.cpp) and hands what the Hub says to the core.
 *
 * Only the messages a CuBit browser window acts on are declared here. Every
 * other HubClient message is ignored by an override that gen-hub-stubs.py
 * writes from the generated HubClientEndpoint.h at build time, so a Ladybird
 * update that adds messages builds unchanged, and one that changes a handled
 * message fails to compile here, where it must be looked at.
 *
 * Copyright (C) 2026 Jon Andrew
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <Hub/HubClientEndpoint.h>
#include <Hub/HubServerEndpoint.h>
#include <AK/HashMap.h>
#include <LibIPC/ConnectionToServer.h>

namespace CuBitBrowser {

class BrowserCore;

class HubLink final
    : public IPC::ConnectionToServer<HubClientEndpoint, HubServerEndpoint>
    , public HubClientEndpoint {
    C_OBJECT_ABSTRACT(HubLink)

public:
    HubLink(NonnullOwnPtr<IPC::Transport>, BrowserCore&);

    // Frames: the Compositor's backing stores, shown from CPU memory.
    virtual void view_install_backing_stores(u64 view_id, u64 page_id, Vector<i32> bitmap_ids, Vector<Gfx::SharedImage> backing_stores) override;
    virtual void view_add_backing_stores(u64 view_id, Vector<i32> bitmap_ids, Vector<Gfx::SharedImage> backing_stores) override;
    virtual void view_retire_backing_stores(u64 view_id, Vector<i32> bitmap_ids) override;
    virtual void view_present_backing_store(u64 view_id, u64 page_id, i32 bitmap_id, Gfx::IntSize size, double device_pixel_ratio) override;
    virtual void view_accept_presented_backing_store(u64 view_id, i32 bitmap_id, Gfx::IntRect damage_rect) override;
    virtual void view_keep_front_backing_store_as_backup(u64 view_id) override;
    virtual void view_clear_backup_backing_store(u64 view_id) override;
    virtual void view_clear_backing_stores(u64 view_id) override;

    // The tab's state.
    virtual void view_state_changed(u64 view_id, Hub::ViewState state) override;
    virtual void view_title_change(u64 view_id, Utf16String title) override;
    virtual void view_url_change(u64 view_id, URL::URL url) override;
    virtual void view_loading_state_change(u64 view_id, bool is_loading) override;
    virtual void view_load_finish(u64 view_id, URL::URL url) override;
    virtual void view_link_hover(u64 view_id, URL::URL url) override;
    virtual void view_link_unhover(u64 view_id) override;
    virtual void view_cursor_change(u64 view_id, Gfx::Cursor cursor) override;
    virtual void view_page_background_color_change(u64 view_id, Gfx::Color color) override;
    virtual void view_web_content_crashed(u64 view_id, WebView::ViewImplementation::WebContentCrashReason reason) override;

    // Input coming back.
    virtual void view_finish_handling_key_event(u64 view_id, u64 input_id, Web::KeyEvent event) override;
    virtual void view_finish_handling_mouse_event(u64 view_id, u64 input_id, Web::MouseEvent event, Web::EventResult result) override;
    virtual void view_release_input(u64 view_id, u64 input_id) override;

    // What the page asks of the window.
    virtual void view_request_context_menu(u64 view_id, WebView::ContextMenuRequest request) override;
    virtual void app_set_clipboard_text(String text, WebView::Application::ClipboardType type) override;
    virtual void app_read_clipboard_text(WebView::Application::ClipboardType type, IPC::Reply<Utf16String> reply) override;
    virtual void app_read_clipboard_item(IPC::Reply<Web::Clipboard::SystemClipboardItem> reply) override;
    virtual void view_request_alert(u64 view_id, URL::Origin origin, Utf16String message, IPC::Reply<> reply) override;
    virtual void view_request_confirm(u64 view_id, URL::Origin origin, Utf16String message, IPC::Reply<bool> reply) override;
    virtual void view_request_prompt(u64 view_id, URL::Origin origin, Utf16String message, Utf16String default_value, IPC::Reply<Optional<Utf16String>> reply) override;

    // History, favicons, and the window's own pages (Stores).
    virtual void view_visited_page(u64 view_id, URL::URL url, Optional<String> title, WebView::HistoryVisitTransition transition) override;
    virtual void view_visited_page_title_change(u64 view_id, URL::URL url, String title) override;
    virtual void view_favicon_change(u64 view_id, Optional<Gfx::ShareableBitmap> favicon, Optional<URL::URL> icon_url, Vector<URL::URL> redirect_sources) override;
    virtual void web_ui_opened(u64 web_ui_id, String host, WebView::IsPrivate is_private) override;
    virtual void web_ui_message(u64 web_ui_id, String name, JsonValue data) override;
    virtual void web_ui_closed(u64 web_ui_id) override;

    // Tabs the page or the Hub opens, closes and shows.
    virtual void app_open_new_tab(Vector<URL::URL> urls) override;
    virtual void app_open_urls_in_new_tabs(Vector<URL::URL> urls) override;
    virtual void app_open_url_in_new_tab(URL::URL url, Web::HTML::ActivateTab activate_tab, Optional<u64> source_view_id, WebView::IsPrivate is_private) override;
    virtual void app_open_view_in_new_tab(u64 view_id, Optional<u64> source_view_id, WebView::IsPrivate is_private, Web::HTML::ActivateTab activate_tab) override;
    virtual void app_open_navigation_in_new_tab(Web::HTML::PreparedNavigationDescriptor navigation, Web::HTML::ActivateTab activate_tab, Optional<u64> source_view_id, WebView::IsPrivate is_private) override;
    virtual void view_open_new_view(u64 view_id, u64 new_view_id, Hub::ViewState new_view_state, Web::HTML::ActivateTab activate_tab, Web::HTML::WebViewHints hints) override;
    virtual void view_close(u64 view_id) override;
    virtual void view_activate_tab(u64 view_id) override;

    // Answer a clipboard read the window was asked for (notice CLIPBOARD_READ).
    void answer_clipboard(u64 request_id, StringView text);
    // Answer a modal JS dialog the page asked for (notice DIALOG).
    void answer_dialog(u64 view_id, bool accepted, Utf16String response);

private:
    virtual void die() override;
    u64 m_next_clipboard_request_id { 0 };
    HashMap<u64, IPC::Reply<Utf16String>> m_text_reads;
    HashMap<u64, IPC::Reply<Web::Clipboard::SystemClipboardItem>> m_item_reads;
    HashMap<u64, IPC::Reply<>> m_alert_replies;
    HashMap<u64, IPC::Reply<bool>> m_confirm_replies;
    HashMap<u64, IPC::Reply<Optional<Utf16String>>> m_prompt_replies;

    BrowserCore& m_core;

    // Every other message: generated (gen-hub-stubs.py).
#include "HubLinkIgnored.inc"
};

}
