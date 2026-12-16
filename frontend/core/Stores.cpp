/*
 * The browser's history, favicons and bookmarks (Stores.h).
 *
 * Copyright (C) 2026 Jon Andrew
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "Stores.h"
#include "HubLink.h"
#include "WebUIPages.h"

#include <AK/LexicalPath.h>
#include <LibCore/Directory.h>
#include <LibDatabase/Database.h>
#include <LibFileSystem/FileSystem.h>

namespace CuBitBrowser {

class Stores::BookmarkWatch final : public Ladybird::BookmarkStoreObserver {
public:
    AK_ALLOC_WITH_KMALLOC;

    BookmarkWatch(Stores& stores)
        : Ladybird::BookmarkStoreObserver(stores.bookmarks())
        , m_stores(stores)
    {
    }
    virtual void bookmarks_changed() override
    {
        if (m_stores.on_bookmarks_change)
            m_stores.on_bookmarks_change();
    }

private:
    Stores& m_stores;
};

// The pages of the window's own: about:<host>, and their titles.
static constexpr auto HISTORY_HOST = "history"sv;
static constexpr auto HISTORY_TITLE = "History"sv;
static constexpr auto BOOKMARKS_HOST = "bookmarks"sv;
static constexpr auto BOOKMARKS_TITLE = "Bookmarks"sv;
// The files in the data directory (Ladybird's own names).
static constexpr auto HISTORY_DATABASE = "History"sv;
// The entries the window counts at start, at most (a log line).
static constexpr size_t HISTORY_REPORT_LIMIT = 50;
static constexpr auto BOOKMARKS_FILE = "Bookmarks.json"sv;

static StringView journal_mode_name(Database::Database::JournalMode mode)
{
    switch (mode) {
    case Database::Database::JournalMode::Delete:
        return "delete"sv;
    case Database::Database::JournalMode::Truncate:
        return "truncate"sv;
    case Database::Database::JournalMode::Persist:
        return "persist"sv;
    case Database::Database::JournalMode::Memory:
        return "memory"sv;
    case Database::Database::JournalMode::WriteAheadLog:
        return "wal"sv;
    case Database::Database::JournalMode::Off:
        return "off"sv;
    }
    VERIFY_NOT_REACHED();
}

NonnullOwnPtr<Stores> Stores::create(ByteString const& data_directory)
{
    auto stores = adopt_own(*new Stores);

    // As Ladybird's Qt UI: one History database holds favicons and history.
    // Both schemas are checked before either is migrated, so a database a
    // newer Ladybird made is left as it is.
    auto opened = [&]() -> ErrorOr<bool> {
        if (data_directory.is_empty())
            return false;
        TRY(Core::Directory::create(data_directory, Core::Directory::CreateDirectories::Yes));
        auto database_path = ByteString::formatted("{}/{}.db", data_directory, HISTORY_DATABASE);
        bool const existed = FileSystem::exists(database_path);
        auto database = TRY(Database::Database::create(data_directory, HISTORY_DATABASE));
        // What SQLite applied (CuBit's is built without WAL: DELETE), and
        // whether an earlier run's history was there.
        dbgln("cubit-browser: history in {} ({}; journal mode {})", database_path,
            existed ? "kept from before"sv : "new"sv, journal_mode_name(database->options().journal_mode));
        auto favicons = TRY(WebView::FaviconStore::migrate_schema(database, Database::MigrationMode::CheckOnly));
        auto history = TRY(WebView::HistoryStore::migrate_schema(database, Database::MigrationMode::CheckOnly));
        if (favicons != Database::MigrationOutcome::Success || history != Database::MigrationOutcome::Success)
            return false;
        if (TRY(WebView::FaviconStore::migrate_schema(database)) != Database::MigrationOutcome::Success)
            return false;
        if (TRY(WebView::HistoryStore::migrate_schema(database)) != Database::MigrationOutcome::Success)
            return false;
        stores->m_favicons = TRY(WebView::FaviconStore::create(database));
        stores->m_history = TRY(WebView::HistoryStore::create(database));
        return true;
    }();
    if (opened.is_error())
        warnln("cubit-browser: history kept in memory ({}): {}", data_directory, opened.error());
    stores->m_persistent = !opened.is_error() && opened.value();
    if (!stores->m_persistent) {
        stores->m_favicons = WebView::FaviconStore::create();
        stores->m_history = WebView::HistoryStore::create(*stores->m_favicons);
    }
    if (stores->m_persistent) {
        // What an earlier run left (a restart's test): how many entries, at
        // most HISTORY_REPORT_LIMIT, and the latest.
        auto entries = stores->m_history->list_entries({}, 0, HISTORY_REPORT_LIMIT);
        if (entries.is_empty())
            dbgln("cubit-browser: history holds no entries");
        else
            dbgln("cubit-browser: history holds {}{} entries; the latest {}", entries.size(),
                entries.size() == HISTORY_REPORT_LIMIT ? " or more"sv : ""sv, entries.first().url);
    }

    // Bookmarks: a JSON file beside it. Without a directory they live in
    // memory (the store logs that it cannot read or write the file).
    auto bookmarks_path = data_directory.is_empty() ? ByteString {} : LexicalPath::join(data_directory, BOOKMARKS_FILE).string();
    stores->m_bookmarks = make<Ladybird::BookmarkStore>(Ladybird::BookmarkStore::create(move(bookmarks_path), *stores->m_favicons));
    stores->m_bookmark_watch = make<BookmarkWatch>(*stores);
    return stores;
}

Stores::~Stores()
{
    // The pages and the watch observe the bookmark store: they go first.
    m_pages.clear();
    m_bookmark_watch = nullptr;
}

void Stores::visited(URL::URL const& url, Optional<String> const& title, WebView::HistoryVisitTransition transition)
{
    m_history->record_visit(url, title, UnixDateTime::now(), transition);
    if (auto hash = m_favicon_hashes.get(url.serialize()); hash.has_value())
        m_history->update_favicon(url, *hash);
}

void Stores::visited_title(URL::URL const& url, String const& title)
{
    m_history->update_title(url, title);
}

void Stores::favicon(URL::URL const& url, ByteBuffer png, Optional<URL::URL const&> icon_url, ReadonlySpan<URL::URL> redirect_sources)
{
    auto hash = m_favicons->add_favicon(move(png));
    if (!hash.has_value())
        return;
    m_favicon_hashes.set(url.serialize(), *hash);
    m_history->update_favicon(url, *hash);
    m_bookmarks->update_favicon(url, *hash, icon_url, redirect_sources);
}

bool Stores::toggle_bookmark(URL::URL const& url, Optional<String> title)
{
    if (auto bookmark = m_bookmarks->find_bookmark_by_url(url); bookmark.has_value()) {
        m_bookmarks->remove_item(bookmark->id);
        return false;
    }
    Optional<String> favicon_hash;
    if (auto hash = m_favicon_hashes.get(url.serialize()); hash.has_value())
        favicon_hash = *hash;
    m_bookmarks->add_bookmark(url, move(title), move(favicon_hash));
    return true;
}

void Stores::register_pages(HubLink& hub)
{
    hub.async_add_web_ui_page(MUST(String::from_utf8(HISTORY_HOST)), MUST(String::from_utf8(HISTORY_TITLE)));
    hub.async_add_web_ui_page(MUST(String::from_utf8(BOOKMARKS_HOST)), MUST(String::from_utf8(BOOKMARKS_TITLE)));
}

void Stores::page_opened(HubLink& hub, u64 web_ui_id, String const& host)
{
    if (host == HISTORY_HOST)
        m_pages.set(web_ui_id, make<HistoryPage>(hub, web_ui_id, *this));
    else if (host == BOOKMARKS_HOST)
        m_pages.set(web_ui_id, make<BookmarksPage>(hub, web_ui_id, *this));
}

void Stores::page_message(u64 web_ui_id, String const& name, JsonValue const& data)
{
    if (auto page = m_pages.get(web_ui_id); page.has_value())
        (*page)->received_message(name, data);
}

void Stores::page_closed(u64 web_ui_id)
{
    m_pages.remove(web_ui_id);
}

}
