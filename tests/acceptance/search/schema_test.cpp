// SPDX-License-Identifier: GPL-3.0-or-later
// Acceptance tests for specs/search/spec.md: schema version 3 and its
// migration (requirement 1), and the index agreeing with the files whatever
// writes them (requirement 2).

#include <ks/ipc/messages.h>
#include <ks/library/database.h>
#include <ks/library/folders.h>

#include "scanner_support.h"
#include "search_support.h"
#include <SQLiteCpp/SQLiteCpp.h>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstddef>
#include <expected>
#include <filesystem>
#include <set>
#include <span>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;
using namespace std::chrono_literals;
using ks::library_core::test::at;
using ks::library_core::test::backups;
using ks::library_core::test::kT0;
using ks::library_core::test::query_int;
using ks::library_core::test::TempDir;
using ks::search::test::index_problem;
using ks::search::test::paths_found_in;

std::vector<std::string> columns(const SQLite::Database& db, const std::string& table) {
    SQLite::Statement query{db, "SELECT name FROM pragma_table_info(?) ORDER BY cid"};
    query.bind(1, table);
    std::vector<std::string> names;
    while (query.executeStep()) {
        names.push_back(query.getColumn(0).getString());
    }
    return names;
}

/// The SQL that created `name`, lower case, without white space.
std::string schema_sql(const SQLite::Database& db, const std::string& name) {
    SQLite::Statement query{db, "SELECT sql FROM sqlite_schema WHERE name = ?"};
    query.bind(1, name);
    if (!query.executeStep()) {
        return {};
    }
    std::string sql;
    for (const char c : query.getColumn(0).getString()) {
        if (std::isspace(static_cast<unsigned char>(c)) == 0) {
            sql += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        }
    }
    return sql;
}

/// The triggers on `table`, sorted.
std::vector<std::string> triggers_on(const SQLite::Database& db, const std::string& table) {
    SQLite::Statement query{db, "SELECT name FROM sqlite_schema WHERE type = 'trigger' AND "
                                "tbl_name = ? ORDER BY name"};
    query.bind(1, table);
    std::vector<std::string> names;
    while (query.executeStep()) {
        names.push_back(query.getColumn(0).getString());
    }
    return names;
}

/// Inserts a present file at `path` in music folder 1, with a track of its
/// own, whose title is `title`, through a schema without the index.
void insert_file(SQLite::Database& db, int number, const std::string& path,
                 const std::string& title) {
    db.exec("INSERT INTO tracks (hash, hash_version, codec, sample_rate, channels, frames) "
            "VALUES (randomblob(16), 2, 'mp3', 44100, 2, 1000)");
    SQLite::Statement insert{
        db, "INSERT INTO files (folder_id, path, size, mtime_ns, ctime_ns, added_at, track_id, "
            "title, artist, album, album_artist, genre, comment, composer, remixer, label, "
            "grouping, year, track_number, bpm, initial_key) VALUES (1, ?, ?, 1, 1, 1, "
            "last_insert_rowid(), ?, 'Old Artist', '', '', '', '', '', '', '', '', '', '', '', "
            "'')"};
    insert.bind(1, path);
    insert.bind(2, number);
    insert.bind(3, title);
    insert.exec();
}

/// A script for the fake reader: the audio `audio`, with a title and an
/// artist.
ks::scanner::test::Script song(const std::string& title, const std::string& artist,
                               const std::string& audio) {
    ks::scanner::test::Script script;
    script.audio = audio;
    std::span{script.tags}[static_cast<std::size_t>(ks::ipc::TagField::Title)] = title;
    std::span{script.tags}[static_cast<std::size_t>(ks::ipc::TagField::Artist)] = artist;
    return script;
}

} // namespace

TEST_CASE("Search: schema version 3", "[search]") {
    const TempDir dir;

    SECTION("a new library") {
        const fs::path library = dir.path() / "library";
        std::expected<ks::library::Database, ks::library::OpenFailure> db =
            ks::library::open_writer(library, true, at(kT0));
        REQUIRE(db.has_value());
        // Later steps add versions of their own.
        CHECK(ks::library::kSchemaVersion >= 3);
        CHECK(db->schema_version() == ks::library::kSchemaVersion);
        SQLite::Database& connection = *db->connection();
        CHECK(connection.execAndGet("PRAGMA user_version").getInt() == ks::library::kSchemaVersion);
        CHECK(columns(connection, "files_search") ==
              std::vector<std::string>{"title", "artist", "album", "genre", "comment", "remixer",
                                       "label", "path"});
        const std::string sql = schema_sql(connection, "files_search");
        CAPTURE(sql);
        CHECK(sql.contains("usingfts5"));
        CHECK(sql.contains("content='files'"));
        CHECK(sql.contains("content_rowid='id'"));
        CHECK(sql.contains("tokenize='unicode61remove_diacritics2'"));
        CHECK(sql.contains("prefix='123'"));
        CHECK(triggers_on(connection, "files") == std::vector<std::string>{"files_search_delete",
                                                                           "files_search_insert",
                                                                           "files_search_update"});
        CHECK(schema_sql(connection, "files_search_update")
                  .contains("afterupdateoftitle,artist,album,genre,comment,remixer,label,"
                            "pathonfiles"));
    }

    SECTION("a version 2 library with files is migrated, and its files indexed") {
        const fs::path library = dir.path() / "old";
        REQUIRE(ks::library::migrations().size() >= 2);
        {
            // Written by step 4's schema: migrations 1 and 2.
            std::expected<ks::library::Database, ks::library::OpenFailure> db =
                ks::library::open_writer(library, true, at(kT0),
                                         ks::library::migrations().first(2));
            REQUIRE(db.has_value());
            REQUIRE(db->schema_version() == 2);
            SQLite::Database& connection = *db->connection();
            connection.exec("INSERT INTO music_folders (path, added_at) VALUES ('/music', 1)");
            insert_file(connection, 1, "House/first.mp3", "Migrated Song");
            insert_file(connection, 2, "Techno/second.mp3", "Another Tune");
            insert_file(connection, 3, "Techno/third.mp3", "Migrated Again");
        }
        {
            std::expected<ks::library::Database, ks::library::OpenFailure> db =
                ks::library::open_writer(library, true, at(kT0 + 60s));
            REQUIRE(db.has_value());
            CHECK(db->schema_version() == ks::library::kSchemaVersion);
            CHECK(db->backup() == ks::library::BackupOutcome::Made);
        }
        REQUIRE(backups(library).size() == 1);
        CHECK(query_int(library / "backups" / backups(library).front(), "PRAGMA user_version") ==
              2);
        CHECK(index_problem(library / ks::library::kDatabaseName).empty());
        CHECK(paths_found_in(library, "migrated") ==
              std::set<std::string>{"House/first.mp3", "Techno/third.mp3"});
        CHECK(paths_found_in(library, "techno") ==
              std::set<std::string>{"Techno/second.mp3", "Techno/third.mp3"});
        CHECK(paths_found_in(library, "old artist").size() == 3);
    }

    SECTION("a version 1 library is migrated to the program's version") {
        const fs::path library = dir.path() / "older";
        {
            std::expected<ks::library::Database, ks::library::OpenFailure> db =
                ks::library::open_writer(library, true, at(kT0),
                                         ks::library::migrations().first(1));
            REQUIRE(db.has_value());
            REQUIRE(db->schema_version() == 1);
        }
        std::expected<ks::library::Database, ks::library::OpenFailure> db =
            ks::library::open_writer(library, true, at(kT0 + 60s));
        REQUIRE(db.has_value());
        CHECK(db->schema_version() == ks::library::kSchemaVersion);
        CHECK(columns(*db->connection(), "files_search").size() == 8);
    }
}

TEST_CASE("Search: the index follows the files", "[search]") {
    using ks::scanner::test::Library;
    using ks::scanner::test::rewrite;
    using ks::scanner::test::Script;
    using ks::scanner::test::write_script;
    constexpr std::chrono::sys_seconds kT1 = kT0 + std::chrono::days{1};

    Library lib;
    const fs::path one = lib.add_folder("one");
    const fs::path two = lib.add_folder("two");
    const fs::path database = lib.database();
    const fs::path library = lib.library();
    write_script(one / "retag.mp3", song("Alpha Tune", "First Artist", "audio retag"));
    write_script(one / "beforemove.mp3", song("Moving Tune", "Mover", "audio move"));
    write_script(one / "gone.mp3", song("Vanishing Tune", "Ghost", "audio gone"));
    write_script(one / "refuse.mp3", song("Refusing Tune", "Refuser", "audio refuse"));
    write_script(two / "other.mp3", song("Staying Tune", "Stayer", "audio other"));

    // Added.
    static_cast<void>(lib.scan(kT1));
    CHECK(index_problem(database).empty());
    CHECK(paths_found_in(library, "tune") == std::set<std::string>{"beforemove.mp3", "gone.mp3",
                                                                   "other.mp3", "refuse.mp3",
                                                                   "retag.mp3"});

    // Retagged.
    rewrite(one / "retag.mp3", song("Gamma Tune", "First Artist", "audio retag"));
    static_cast<void>(lib.scan(kT1 + std::chrono::days{1}));
    CHECK(index_problem(database).empty());
    CHECK(paths_found_in(library, "alpha").empty());
    CHECK(paths_found_in(library, "gamma") == std::set<std::string>{"retag.mp3"});

    // Moved to a new path.
    fs::create_directories(one / "aftermove");
    fs::rename(one / "beforemove.mp3", one / "aftermove" / "renamed.mp3");
    static_cast<void>(lib.scan(kT1 + std::chrono::days{2}));
    CHECK(index_problem(database).empty());
    CHECK(paths_found_in(library, "path:beforemove").empty());
    CHECK(paths_found_in(library, "path:aftermove") ==
          std::set<std::string>{"aftermove/renamed.mp3"});
    CHECK(paths_found_in(library, "mover") == std::set<std::string>{"aftermove/renamed.mp3"});

    // Missing, and back again.
    fs::remove(one / "gone.mp3");
    static_cast<void>(lib.scan(kT1 + std::chrono::days{3}));
    CHECK(index_problem(database).empty());
    CHECK(paths_found_in(library, "ghost").empty());
    write_script(one / "gone.mp3", song("Vanishing Tune", "Ghost", "audio gone"));
    static_cast<void>(lib.scan(kT1 + std::chrono::days{4}));
    CHECK(index_problem(database).empty());
    CHECK(paths_found_in(library, "ghost") == std::set<std::string>{"gone.mp3"});

    // Refused, which empties its tags.
    Script refused = song("Refusing Tune", "Refuser", "audio refuse");
    refused.refuse = "a bad file";
    rewrite(one / "refuse.mp3", refused);
    static_cast<void>(lib.scan(kT1 + std::chrono::days{5}));
    CHECK(index_problem(database).empty());
    CHECK(paths_found_in(library, "refuser").empty());
    CHECK(paths_found_in(library, "path:refuse").empty());

    // Removed with its music folder.
    {
        std::expected<ks::library::Database, ks::library::OpenFailure> db =
            lib.writer(kT1 + std::chrono::days{6});
        REQUIRE(ks::library::remove_music_folder(*db, one).has_value());
    }
    CHECK(index_problem(database).empty());
    CHECK(paths_found_in(library, "tune") == std::set<std::string>{"other.mp3"});
    CHECK(paths_found_in(library, "gamma").empty());
}
