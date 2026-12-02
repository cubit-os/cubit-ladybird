/*
 * The browser's own pages that the window answers (about:history,
 * about:bookmarks): each open one talks to its page through the Hub
 * (web_ui_message one way, send_web_ui_message the other), the Hub not
 * knowing what the page is about.
 *
 * Adapted from Ladybird's UI/Qt/WebUIPage.h, HistoryPage.cpp and
 * BookmarksPage.cpp:
 *   Copyright (c) 2026, Tim Flynn <trflynn89@ladybird.org>
 *   Copyright (c) 2026-present, the Ladybird developers.
 * CuBit changes Copyright (C) 2026 Jon Andrew.
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/JsonValue.h>
#include <AK/String.h>
#include <UI/Qt/BookmarkStore.h>

namespace CuBitBrowser {

class HubLink;
class Stores;

class WebUIPage {
public:
    AK_ALLOC_WITH_KMALLOC;

    virtual ~WebUIPage() = default;
    virtual void received_message(String const& name, JsonValue const& data) = 0;

protected:
    WebUIPage(HubLink& hub, u64 web_ui_id)
        : m_hub(hub)
        , m_web_ui_id(web_ui_id)
    {
    }
    void send_message(String name, JsonValue data) const;

private:
    HubLink& m_hub;
    u64 m_web_ui_id { 0 };
};

// about:history: the visits, newest first, searchable; remove one, or
// forget a site.
class HistoryPage final : public WebUIPage {
public:
    HistoryPage(HubLink& hub, u64 web_ui_id, Stores& stores)
        : WebUIPage(hub, web_ui_id)
        , m_stores(stores)
    {
    }
    virtual void received_message(String const& name, JsonValue const& data) override;

private:
    void load_history_entries(JsonValue const&);
    void remove_history_entry(JsonValue const&);
    void forget_history_site(JsonValue const&);

    Stores& m_stores;
};

// about:bookmarks: the bookmarks and folders; move, import, a new folder.
class BookmarksPage final
    : public WebUIPage
    , public Ladybird::BookmarkStoreObserver {
public:
    BookmarksPage(HubLink& hub, u64 web_ui_id, Stores& stores);
    virtual void received_message(String const& name, JsonValue const& data) override;
    virtual void bookmarks_changed() override { load_bookmarks(); }

private:
    void load_bookmarks();
    void move_item(JsonValue const&);
    void new_folder(JsonValue const&);
    void import_bookmarks(JsonValue const&);

    Stores& m_stores;
};

}
