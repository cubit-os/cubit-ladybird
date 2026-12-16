/*
 * The browser's history, favicons and bookmarks, and the pages of its own
 * that show them (about:history, about:bookmarks). LibWebView's stores, as
 * Ladybird's Qt UI keeps them: the History database (favicons and history,
 * LibDatabase) and Bookmarks.json, both in the window's data directory,
 * its own place. Without one (or when the database cannot be opened) they
 * live in memory for the session.
 *
 * Everything here runs on the core's thread (BrowserCore.cpp), where the
 * Hub's messages arrive.
 *
 * Copyright (C) 2026 Jon Andrew
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <AK/ByteString.h>
#include <AK/Function.h>
#include <AK/HashMap.h>
#include <AK/JsonValue.h>
#include <AK/NonnullOwnPtr.h>
#include <AK/Optional.h>
#include <AK/OwnPtr.h>
#include <AK/String.h>
#include <LibURL/URL.h>
#include <LibWebView/FaviconStore.h>
#include <LibWebView/Forward.h>
#include <LibWebView/HistoryStore.h>
#include <UI/Qt/BookmarkStore.h>

namespace CuBitBrowser {

class HubLink;
class WebUIPage;

class Stores {
public:
    AK_ALLOC_WITH_KMALLOC;

    // data_directory: where History and Bookmarks.json live (made if
    // missing); empty keeps them in memory.
    static NonnullOwnPtr<Stores> create(ByteString const& data_directory);
    ~Stores();

    WebView::FaviconStore& favicons() { return *m_favicons; }
    WebView::HistoryStore& history() { return *m_history; }
    Ladybird::BookmarkStore& bookmarks() { return *m_bookmarks; }
    bool persistent() const { return m_persistent; }

    // The Hub's view of a page visit, a later title and a favicon.
    void visited(URL::URL const&, Optional<String> const& title, WebView::HistoryVisitTransition);
    void visited_title(URL::URL const&, String const& title);
    void favicon(URL::URL const&, ByteBuffer png, Optional<URL::URL const&> icon_url = {}, ReadonlySpan<URL::URL> redirect_sources = {});

    // Called when the bookmarks change (from the window or a bookmarks page).
    Function<void()> on_bookmarks_change;

    // Bookmark the page, or remove its bookmark: whether it is one after.
    bool toggle_bookmark(URL::URL const&, Optional<String> title);
    bool is_bookmarked(URL::URL const& url) const { return m_bookmarks->is_bookmarked(url); }

    // The pages of the window's own: offered to the Hub once connected,
    // and answered here when a tab opens one.
    void register_pages(HubLink&);
    void page_opened(HubLink&, u64 web_ui_id, String const& host);
    void page_message(u64 web_ui_id, String const& name, JsonValue const& data);
    void page_closed(u64 web_ui_id);

private:
    Stores() = default;

    OwnPtr<WebView::FaviconStore> m_favicons;
    OwnPtr<WebView::HistoryStore> m_history;
    OwnPtr<Ladybird::BookmarkStore> m_bookmarks;
    class BookmarkWatch;
    OwnPtr<BookmarkWatch> m_bookmark_watch;
    // A page's favicon by its URL, until the visit that names it is recorded.
    HashMap<String, String> m_favicon_hashes;
    HashMap<u64, NonnullOwnPtr<WebUIPage>> m_pages;
    bool m_persistent { false };
};

}
