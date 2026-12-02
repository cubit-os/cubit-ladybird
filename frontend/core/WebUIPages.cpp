/*
 * Adapted from Ladybird's UI/Qt/WebUIPage.cpp, HistoryPage.cpp and
 * BookmarksPage.cpp:
 *   Copyright (c) 2026, Tim Flynn <trflynn89@ladybird.org>
 *   Copyright (c) 2026-present, the Ladybird developers.
 * CuBit changes Copyright (C) 2026 Jon Andrew.
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include "WebUIPages.h"
#include "HubLink.h"
#include "Stores.h"

#include <AK/Base64.h>
#include <AK/JsonArray.h>
#include <AK/JsonObject.h>
#include <LibURL/Parser.h>

namespace CuBitBrowser {

void WebUIPage::send_message(String name, JsonValue data) const
{
    m_hub.async_send_web_ui_message(m_web_ui_id, move(name), move(data));
}

// about:history asks for a page of entries at a time (upstream's sizes).
static constexpr size_t DEFAULT_HISTORY_PAGE_SIZE = 50;
static constexpr size_t MAX_HISTORY_PAGE_SIZE = 100;

static Optional<String> site_key_for_entry(WebView::HistoryEntry const& entry)
{
    auto parsed_url = URL::Parser::basic_parse(entry.url);
    if (!parsed_url.has_value())
        return {};
    if (!parsed_url->host().has_value() || parsed_url->host()->is_empty_host())
        return {};
    if (auto registrable_domain = parsed_url->host()->registrable_domain(); registrable_domain.has_value())
        return registrable_domain.release_value();
    return MUST(String::from_utf8(parsed_url->serialized_host()));
}

static JsonObject serialize_history_entry(WebView::HistoryEntry const& entry)
{
    String favicon_base64_png;
    if (entry.favicon_png.has_value()) {
        if (auto encoded = encode_base64(entry.favicon_png->bytes()); !encoded.is_error())
            favicon_base64_png = encoded.release_value();
    }

    JsonObject serialized;
    serialized.set("url"sv, entry.url);
    serialized.set("title"sv, entry.title.value_or(String {}));
    serialized.set("faviconBase64Png"sv, move(favicon_base64_png));
    serialized.set("visitCount"sv, entry.visit_count);
    serialized.set("lastVisitedTime"sv, entry.last_visited_time.milliseconds_since_epoch());
    serialized.set("siteKey"sv, site_key_for_entry(entry).value_or(String {}));
    return serialized;
}

void HistoryPage::received_message(String const& name, JsonValue const& data)
{
    if (name == "loadHistoryEntries"sv)
        load_history_entries(data);
    else if (name == "removeHistoryEntry"sv)
        remove_history_entry(data);
    else if (name == "forgetHistorySite"sv)
        forget_history_site(data);
}

void HistoryPage::load_history_entries(JsonValue const& data)
{
    if (!data.is_object())
        return;
    auto const& object = data.as_object();

    auto offset = object.get_integer<size_t>("offset"sv).value_or(0);
    auto limit = object.get_integer<size_t>("limit"sv);
    auto request_id = object.get_integer<i64>("requestId"sv).value_or(0);
    auto query = object.get_string("query"sv).value_or(String {});
    limit = limit.has_value() ? min(*limit, MAX_HISTORY_PAGE_SIZE) : DEFAULT_HISTORY_PAGE_SIZE;

    auto entries = m_stores.history().list_entries(query, offset, *limit + 1);
    auto has_more = entries.size() > *limit;
    if (has_more)
        entries.resize(*limit);

    JsonArray serialized_entries;
    serialized_entries.ensure_capacity(entries.size());
    for (auto const& entry : entries)
        serialized_entries.must_append(serialize_history_entry(entry));

    JsonObject result;
    result.set("requestId"sv, request_id);
    result.set("query"sv, query);
    result.set("offset"sv, offset);
    result.set("hasMore"sv, has_more);
    result.set("entries"sv, move(serialized_entries));
    send_message("loadHistoryEntries"_string, move(result));
}

static Optional<URL::URL> url_of(JsonValue const& data)
{
    if (!data.is_object())
        return {};
    auto url = data.as_object().get_string("url"sv);
    if (!url.has_value())
        return {};
    return URL::Parser::basic_parse(*url);
}

void HistoryPage::remove_history_entry(JsonValue const& data)
{
    auto url = url_of(data);
    if (!url.has_value())
        return;
    // NB: What was typed to reach a bookmarked page stays, so the location field keeps offering it.
    auto engagements = m_stores.is_bookmarked(*url) ? WebView::RemoveHistoryEntryEngagements::No : WebView::RemoveHistoryEntryEngagements::Yes;
    m_stores.history().remove_entry_for_url(*url, engagements);
}

void HistoryPage::forget_history_site(JsonValue const& data)
{
    if (auto url = url_of(data); url.has_value())
        m_stores.history().remove_entries_for_same_site(*url);
}

BookmarksPage::BookmarksPage(HubLink& hub, u64 web_ui_id, Stores& stores)
    : WebUIPage(hub, web_ui_id)
    , Ladybird::BookmarkStoreObserver(stores.bookmarks())
    , m_stores(stores)
{
}

void BookmarksPage::received_message(String const& name, JsonValue const& data)
{
    if (name == "loadBookmarks"sv)
        load_bookmarks();
    else if (name == "moveItem"sv)
        move_item(data);
    else if (name == "newFolder"sv)
        new_folder(data);
    else if (name == "importBookmarks"sv)
        import_bookmarks(data);
    // showContextMenu and exportBookmarks need the window's menu and file
    // dialog (not wired yet): ignored.
}

void BookmarksPage::load_bookmarks()
{
    auto& store = m_stores.bookmarks();
    auto items = store.serialize_items([&store](String const& favicon_hash) { return store.favicon_png(favicon_hash); });
    send_message("loadBookmarks"_string, move(items));
}

void BookmarksPage::move_item(JsonValue const& data)
{
    if (!data.is_object())
        return;
    auto const& object = data.as_object();
    auto id = object.get_string("id"sv);
    auto index = object.get_integer<size_t>("index"sv);
    if (!id.has_value() || !index.has_value())
        return;
    auto target_folder_id = object.get_string("targetFolderId"sv);
    m_stores.bookmarks().move_item(*id, target_folder_id, *index);
}

void BookmarksPage::new_folder(JsonValue const& data)
{
    Optional<String> target_folder_id;
    if (data.is_object()) {
        if (auto folder_id = data.as_object().get_string("targetFolderId"sv); folder_id.has_value())
            target_folder_id = *folder_id;
    }
    // NB: Named here; renaming waits for the page's context menu.
    m_stores.bookmarks().add_folder("New Folder"_string, target_folder_id);
}

void BookmarksPage::import_bookmarks(JsonValue const& data)
{
    if (data.is_array())
        m_stores.bookmarks().import_items(data.as_array());
}

}
