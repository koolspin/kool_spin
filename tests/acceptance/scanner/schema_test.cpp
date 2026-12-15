// SPDX-License-Identifier: GPL-3.0-or-later
// Acceptance tests for specs/scanner/spec.md: schema version 2 (requirement
// 1), what files and tracks hold (requirements 2 and 3), and removing a
// music folder (requirements 4 and 5).

#include <ks/library/database.h>
#include <ks/library/files.h>
#include <ks/library/folders.h>

#include "scanner_support.h"
#include <SQLiteCpp/SQLiteCpp.h>
#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <expected>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

namespace {

using namespace ks::scanner::test;
using ks::library_core::test::backups;
using ks::library_core::test::Finished;
using ks::library_core::test::query_int;
using ks::library_core::test::run_library;

std::vector<std::string> columns(const SQLite::Database& db, const std::string& table) {
    SQLite::Statement query{db, "SELECT name FROM pragma_table_info(?) ORDER BY cid"};
    query.bind(1, table);
    std::vector<std::string> names;
    while (query.executeStep()) {
        names.push_back(query.getColumn(0).getString());
    }
    return names;
}

bool strict(const SQLite::Database& db, const std::string& table) {
    SQLite::Statement query{db, "SELECT strict FROM pragma_table_list WHERE name = ?"};
    query.bind(1, table);
    return query.executeStep() && query.getColumn(0).getInt() == 1;
}

/// The columns an index covers, in order.
std::vector<std::string> index_columns(const SQLite::Database& db, const std::string& index) {
    SQLite::Statement query{db, "SELECT name FROM pragma_index_info(?) ORDER BY seqno"};
    query.bind(1, index);
    std::vector<std::string> names;
    while (query.executeStep()) {
        names.push_back(query.getColumn(0).getString());
    }
    return names;
}

std::string index_table(const SQLite::Database& db, const std::string& index) {
    SQLite::Statement query{db, "SELECT tbl_name FROM sqlite_schema WHERE type = 'index' AND "
                                "name = ?"};
    query.bind(1, index);
    return query.executeStep() ? query.getColumn(0).getString() : std::string{};
}

const std::vector<std::string> kFileColumns{
    "id",       "folder_id",     "path",     "size",         "mtime_ns", "ctime_ns",
    "added_at", "missing_since", "track_id", "refused",      "title",    "artist",
    "album",    "album_artist",  "genre",    "comment",      "composer", "remixer",
    "label",    "grouping",      "year",     "track_number", "bpm",      "initial_key",
};

/// Inserts a file in folder 1 at `path`, with `track` and `refused` as SQL
/// values.
void insert_file(SQLite::Database& db, const std::string& path, const std::string& track,
                 const std::string& refused) {
    db.exec("INSERT INTO files (folder_id, path, size, mtime_ns, ctime_ns, added_at, track_id, "
            "refused, title, artist, album, album_artist, genre, comment, composer, remixer, "
            "label, grouping, year, track_number, bpm, initial_key) VALUES (1, '" +
            path + "', 1, 1, 1, 1, " + track + ", " + refused +
            ", '', '', '', '', '', '', '', '', '', '', '', '', '', '')");
}

} // namespace

TEST_CASE("Scanner: schema version 2", "[scanner]") {
    const TempDir dir;

    SECTION("a new library") {
        const fs::path library = dir.path() / "library";
        std::expected<ks::library::Database, ks::library::OpenFailure> db =
            ks::library::open_writer(library, true, at(kT0));
        REQUIRE(db.has_value());
        // Version 2's tables, in a library at the program's version, which
        // later steps raise (specs/search/spec.md).
        CHECK(ks::library::kSchemaVersion >= 2);
        CHECK(db->schema_version() == ks::library::kSchemaVersion);
        SQLite::Database& connection = *db->connection();
        CHECK(connection.execAndGet("PRAGMA user_version").getInt() == ks::library::kSchemaVersion);
        CHECK(columns(connection, "music_folders") ==
              std::vector<std::string>{"id", "path", "added_at", "scanned_at"});
        CHECK(columns(connection, "tracks") ==
              std::vector<std::string>{"id", "hash", "hash_version", "codec", "sample_rate",
                                       "channels", "frames"});
        CHECK(columns(connection, "files") == kFileColumns);
        CHECK(strict(connection, "tracks"));
        CHECK(strict(connection, "files"));
        CHECK(index_table(connection, "files_by_track") == "files");
        CHECK(index_columns(connection, "files_by_track") == std::vector<std::string>{"track_id"});
    }

    SECTION("a version 1 library is migrated") {
        const fs::path library = dir.path() / "old";
        {
            // Written by step 2's schema: migration 1 alone.
            const std::span<const ks::library::Migration> first =
                ks::library::migrations().first(1);
            std::expected<ks::library::Database, ks::library::OpenFailure> db =
                ks::library::open_writer(library, true, at(kT0), first);
            REQUIRE(db.has_value());
            REQUIRE(db->schema_version() == 1);
            db->connection()->exec(
                "INSERT INTO music_folders (path, added_at) VALUES ('/music/one', 1000), "
                "('/music/two', 2000)");
        }
        {
            std::expected<ks::library::Database, ks::library::OpenFailure> db =
                ks::library::open_writer(library, true, at(kT0 + 60s));
            REQUIRE(db.has_value());
            CHECK(db->schema_version() == ks::library::kSchemaVersion);
            CHECK(db->backup() == ks::library::BackupOutcome::Made);
            const std::expected<std::vector<ks::library::MusicFolder>, ks::library::FolderFailure>
                folders = ks::library::music_folders(*db);
            REQUIRE(folders.has_value());
            REQUIRE(folders->size() == 2);
            CHECK(folders->at(0).path == "/music/one");
            CHECK(folders->at(0).added_at == std::chrono::sys_seconds{1000s});
            CHECK_FALSE(folders->at(0).scanned_at.has_value());
            CHECK(folders->at(1).path == "/music/two");
            CHECK(folders->at(1).added_at == std::chrono::sys_seconds{2000s});
            CHECK_FALSE(folders->at(1).scanned_at.has_value());
        }
        REQUIRE(backups(library).size() == 1);
        CHECK(query_int(library / "backups" / backups(library).front(), "PRAGMA user_version") ==
              1);
    }

    SECTION("a file has a track or a refusal, never both and never neither") {
        const fs::path library = dir.path() / "checked";
        std::expected<ks::library::Database, ks::library::OpenFailure> db =
            ks::library::open_writer(library, true, at(kT0));
        REQUIRE(db.has_value());
        SQLite::Database& connection = *db->connection();
        connection.exec("INSERT INTO music_folders (path, added_at) VALUES ('/music', 1)");
        connection.exec("INSERT INTO tracks (hash, hash_version, codec, sample_rate, channels, "
                        "frames) VALUES (zeroblob(16), 2, 'mp3', 44100, 2, 1000)");
        CHECK_NOTHROW(insert_file(connection, "track.mp3", "1", "NULL"));
        CHECK_NOTHROW(insert_file(connection, "refused.mp3", "NULL", "'bad'"));
        CHECK_THROWS(insert_file(connection, "both.mp3", "1", "'bad'"));
        CHECK_THROWS(insert_file(connection, "neither.mp3", "NULL", "NULL"));
        CHECK(connection.execAndGet("SELECT count(*) FROM files").getInt() == 2);
    }
}

TEST_CASE("Scanner: removing a music folder", "[scanner]") {
    Library lib;
    const fs::path one = lib.add_folder("one");
    const fs::path two = lib.add_folder("two");
    write_script(one / "a.mp3", tagged("a", "audio a"));
    write_script(one / "b.mp3", tagged("b", "audio b"));
    write_script(two / "c.mp3", tagged("c", "audio c"));
    write_script(two / "d.mp3", tagged("d", "audio d"));
    static_cast<void>(lib.scan(kT1));
    const ks::library::Listing before = lib.listing();
    REQUIRE(before.files.size() == 4);
    REQUIRE(before.tracks.size() == 4);

    const Finished removed =
        run_library(lib.scratch(), lib.library(), {"folder", "remove", one.string()});
    CAPTURE(removed.err);
    REQUIRE(removed.status == 0);
    const ks::library::Listing after = lib.listing();
    CHECK(paths_in(after, one).empty());
    CHECK(paths_in(after, two) == std::vector<std::string>{"c.mp3", "d.mp3"});
    CHECK(file_at(after, two, "c.mp3") == file_at(before, two, "c.mp3"));
    CHECK(file_at(after, two, "d.mp3") == file_at(before, two, "d.mp3"));
    CHECK(after.tracks == before.tracks);

    // Added again, its files are new rows of the same tracks.
    const Finished added =
        run_library(lib.scratch(), lib.library(), {"folder", "add", one.string()});
    REQUIRE(added.status == 0);
    const ks::library::ScanReport report = lib.scan(kT2);
    CHECK(report_for(report, one).counts == counts(2, 2, 0, 0, 0, 0, 0, 0, 0));
    const ks::library::Listing again = lib.listing();
    for (const std::string name : {"a.mp3", "b.mp3"}) {
        CAPTURE(name);
        const ks::library::File old_file = file_at(before, one, name);
        const ks::library::File new_file = file_at(again, one, name);
        // A new row: added by this scan. (SQLite may give it a removed row's id.)
        CHECK(new_file.added_at == kT2);
        CHECK(new_file.track_id == old_file.track_id);
    }
    CHECK(again.tracks == before.tracks);
}
