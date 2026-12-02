// SPDX-License-Identifier: GPL-3.0-or-later
// build-deps.sh's check that the installed SQLite has WAL off
// (vcpkg/triplets/x64-linux-musl.cmake, SQLITE_OMIT_WAL): asked for WAL, a
// database on disk must keep its DELETE journal.
//   sqlite-journal DIRECTORY     prints the journal mode; exits 0 for "delete"
#include <sqlite3.h>
#include <stdio.h>
#include <string.h>

int main(int argc, char **argv)
{
    if (argc != 2) {
        fprintf(stderr, "usage: sqlite-journal DIRECTORY\n");
        return 2;
    }
    char path[4096];
    snprintf(path, sizeof path, "%s/journal-check.db", argv[1]);
    sqlite3 *database = NULL;
    if (sqlite3_open(path, &database) != SQLITE_OK) {
        fprintf(stderr, "sqlite-journal: open: %s\n", sqlite3_errmsg(database));
        return 1;
    }
    sqlite3_stmt *statement = NULL;
    if (sqlite3_prepare_v2(database, "PRAGMA journal_mode=WAL", -1, &statement, NULL) != SQLITE_OK
        || sqlite3_step(statement) != SQLITE_ROW) {
        fprintf(stderr, "sqlite-journal: pragma: %s\n", sqlite3_errmsg(database));
        return 1;
    }
    const char *mode = (const char *)sqlite3_column_text(statement, 0);
    printf("journal_mode=WAL gives %s (SQLite %s)\n", mode ? mode : "(null)", sqlite3_libversion());
    int deleted = mode && strcmp(mode, "delete") == 0;
    sqlite3_finalize(statement);
    sqlite3_close(database);
    return deleted ? 0 : 1;
}
