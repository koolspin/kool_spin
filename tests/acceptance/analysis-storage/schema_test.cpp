// SPDX-License-Identifier: GPL-3.0-or-later
// Acceptance tests for specs/analysis-storage/spec.md: schema version 4 and
// its migration (requirements 1 and 2).

#include <ks/library/database.h>
#include <ks/library/folders.h>
#include <ks/library/paths.h>

#include "library_support.h"
#include <SQLiteCpp/SQLiteCpp.h>
#include <catch2/catch_test_macros.hpp>

#include <cctype>
#include <chrono>
#include <cstdint>
#include <exception>
#include <expected>
#include <filesystem>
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

/// Inserts a track, and a present file of it at `path` in music folder 1,
/// titled `title`, through schema version 3. The track's ID.
std::int64_t insert_file(SQLite::Database& db, int number, const std::string& path,
                         const std::string& title) {
    db.exec("INSERT INTO tracks (hash, hash_version, codec, sample_rate, channels, frames) "
            "VALUES (randomblob(16), 2, 'mp3', 44100, 2, 441000)");
    const std::int64_t track = db.getLastInsertRowid();
    SQLite::Statement insert{
        db, "INSERT INTO files (folder_id, path, size, mtime_ns, ctime_ns, added_at, track_id, "
            "title, artist, album, album_artist, genre, comment, composer, remixer, label, "
            "grouping, year, track_number, bpm, initial_key) VALUES (1, ?, ?, 1, 1, 1, ?, ?, "
            "'Old Artist', '', '', '', '', '', '', '', '', '', '', '', '')"};
    insert.bind(1, path);
    insert.bind(2, number);
    insert.bind(3, track);
    insert.bind(4, title);
    insert.exec();
    return track;
}

/// True if `sql` runs on `db` without an error.
bool runs(SQLite::Database& db, const std::string& sql) {
    try {
        db.exec(sql);
        return true;
    } catch (const std::exception&) {
        return false;
    }
}

/// The start of an INSERT into `analyses` of every column, for track `id`,
/// followed by the values from `refused` on.
std::string insert_analysis(std::int64_t id, const std::string& versions, const std::string& rest) {
    return "INSERT INTO analyses (track_id, beats_version, loudness_version, waveform_version, "
           "analyzed_at, refused, sample_rate, frames, bpm, first_beat, beats, integrated, "
           "loudness_range, true_peak, points) VALUES (" +
           std::to_string(id) + ", " + versions + ", 1000, " + rest + ")";
}

} // namespace

TEST_CASE("Analysis storage: schema version 4", "[analysis-storage]") {
    const TempDir dir;

    SECTION("a new library") {
        const fs::path library = dir.path() / "library";
        std::expected<ks::library::Database, ks::library::OpenFailure> db =
            ks::library::open_writer(library, true, at(kT0));
        REQUIRE(db.has_value());
        CHECK(ks::library::kSchemaVersion == 4);
        CHECK(db->schema_version() == 4);
        SQLite::Database& connection = *db->connection();
        CHECK(connection.execAndGet("PRAGMA user_version").getInt() == 4);
        CHECK(columns(connection, "analyses") ==
              std::vector<std::string>{"track_id", "beats_version", "loudness_version",
                                       "waveform_version", "analyzed_at", "refused", "sample_rate",
                                       "frames", "bpm", "first_beat", "beats", "integrated",
                                       "loudness_range", "true_peak", "points"});
        const std::string sql = schema_sql(connection, "analyses");
        CAPTURE(sql);
        CHECK(sql.ends_with("strict"));
        CHECK(sql.contains("track_idintegerprimarykeyreferencestracks(id)ondeletecascade"));
    }

    SECTION("what an analysis may be") {
        const fs::path library = dir.path() / "library";
        std::expected<ks::library::Database, ks::library::OpenFailure> db =
            ks::library::open_writer(library, true, at(kT0));
        REQUIRE(db.has_value());
        SQLite::Database& connection = *db->connection();
        connection.exec("INSERT INTO music_folders (path, added_at) VALUES ('/music', 1)");
        const std::int64_t one = insert_file(connection, 1, "one.mp3", "One");
        const std::int64_t two = insert_file(connection, 2, "two.mp3", "Two");
        const std::int64_t three = insert_file(connection, 3, "three.mp3", "Three");

        // A result, with and without a grid, loudness, and peak; a refusal.
        CHECK(runs(connection, insert_analysis(one, "1, 1, 1",
                                               "NULL, 44100, 441000, 120.0, 12.5, 8, -9.5, 6.0, "
                                               "-0.5, 1000")));
        CHECK(runs(connection, insert_analysis(two, "1, 1, 1",
                                               "NULL, 44100, 441000, NULL, NULL, 0, NULL, 0.0, "
                                               "NULL, 1000")));
        CHECK(runs(connection, insert_analysis(three, "1, 1, 1",
                                               "'no audio', NULL, NULL, NULL, NULL, NULL, NULL, "
                                               "NULL, NULL, NULL")));
        connection.exec("DELETE FROM analyses");

        // Both a refusal and a result.
        CHECK_FALSE(runs(connection, insert_analysis(one, "1, 1, 1",
                                                     "'no audio', 44100, 441000, 120.0, 12.5, "
                                                     "8, -9.5, 6.0, -0.5, 1000")));
        CHECK_FALSE(runs(connection, insert_analysis(one, "1, 1, 1",
                                                     "'no audio', NULL, NULL, NULL, NULL, NULL, "
                                                     "NULL, NULL, NULL, 1000")));
        // Neither.
        CHECK_FALSE(runs(connection, insert_analysis(one, "1, 1, 1",
                                                     "NULL, NULL, NULL, NULL, NULL, NULL, NULL, "
                                                     "NULL, NULL, NULL")));
        CHECK_FALSE(runs(connection, insert_analysis(one, "1, 1, 1",
                                                     "NULL, 44100, 441000, NULL, NULL, 8, NULL, "
                                                     "6.0, NULL, NULL")));
        // Half a grid.
        CHECK_FALSE(runs(connection, insert_analysis(one, "1, 1, 1",
                                                     "NULL, 44100, 441000, 120.0, NULL, 8, "
                                                     "-9.5, 6.0, -0.5, 1000")));
        CHECK_FALSE(runs(connection, insert_analysis(one, "1, 1, 1",
                                                     "NULL, 44100, 441000, NULL, 12.5, 8, "
                                                     "-9.5, 6.0, -0.5, 1000")));
        // A version of 0.
        for (const std::string& versions : {"0, 1, 1", "1, 0, 1", "1, 1, 0"}) {
            CAPTURE(versions);
            CHECK_FALSE(runs(connection, insert_analysis(one, versions,
                                                         "NULL, 44100, 441000, 120.0, 12.5, 8, "
                                                         "-9.5, 6.0, -0.5, 1000")));
        }
        // A track that isn't there.
        CHECK_FALSE(runs(connection, insert_analysis(three + 100, "1, 1, 1",
                                                     "'no audio', NULL, NULL, NULL, NULL, NULL, "
                                                     "NULL, NULL, NULL, NULL")));
        // An analysis goes with its track.
        CHECK(runs(connection, insert_analysis(one, "1, 1, 1",
                                               "NULL, 44100, 441000, 120.0, 12.5, 8, -9.5, 6.0, "
                                               "-0.5, 1000")));
        connection.exec("DELETE FROM files WHERE track_id = " + std::to_string(one));
        connection.exec("DELETE FROM tracks WHERE id = " + std::to_string(one));
        CHECK(connection.execAndGet("SELECT count(*) FROM analyses").getInt() == 0);
    }

    SECTION("a version 3 library with files is migrated, and keeps them") {
        const fs::path library = dir.path() / "old";
        REQUIRE(ks::library::migrations().size() >= 3);
        {
            // Written by step 5's schema: migrations 1 to 3.
            std::expected<ks::library::Database, ks::library::OpenFailure> db =
                ks::library::open_writer(library, true, at(kT0),
                                         ks::library::migrations().first(3));
            REQUIRE(db.has_value());
            REQUIRE(db->schema_version() == 3);
            SQLite::Database& connection = *db->connection();
            connection.exec("INSERT INTO music_folders (path, added_at) VALUES ('/music', 1)");
            insert_file(connection, 1, "House/first.mp3", "Migrated Song");
            insert_file(connection, 2, "Techno/second.mp3", "Another Tune");
        }
        {
            std::expected<ks::library::Database, ks::library::OpenFailure> db =
                ks::library::open_writer(library, true, at(kT0 + 60s));
            REQUIRE(db.has_value());
            CHECK(db->schema_version() == 4);
            CHECK(db->backup() == ks::library::BackupOutcome::Made);
        }
        REQUIRE(backups(library).size() == 1);
        CHECK(query_int(library / "backups" / backups(library).front(), "PRAGMA user_version") ==
              3);
        const fs::path file = library / ks::library::kDatabaseName;
        CHECK(query_int(file, "SELECT count(*) FROM music_folders") == 1);
        CHECK(query_int(file, "SELECT count(*) FROM files") == 2);
        CHECK(query_int(file, "SELECT count(*) FROM tracks") == 2);
        CHECK(query_int(file, "SELECT count(*) FROM analyses") == 0);
        CHECK(query_int(file, "SELECT count(*) FROM files_search WHERE files_search MATCH "
                              "'\"migrated\"'") == 1);
    }

    SECTION("a version 1 library is migrated to version 4") {
        const fs::path library = dir.path() / "older";
        {
            const std::expected<ks::library::Database, ks::library::OpenFailure> db =
                ks::library::open_writer(library, true, at(kT0),
                                         ks::library::migrations().first(1));
            REQUIRE(db.has_value());
        }
        const std::expected<ks::library::Database, ks::library::OpenFailure> db =
            ks::library::open_writer(library, true, at(kT0 + 60s));
        REQUIRE(db.has_value());
        CHECK(db->schema_version() == 4);
        CHECK(columns(*db->connection(), "analyses").size() == 15);
    }
}
