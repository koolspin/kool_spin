// SPDX-License-Identifier: GPL-3.0-or-later
// Migration 3 (specs/search/spec.md requirements 1 and 2): the FTS5 index on
// `files`, and the triggers that keep it in step through inserts, updates,
// deletes, and a music folder's cascaded removal.

#include <ks/library/database.h>
#include <ks/library/folders.h>

#include <SQLiteCpp/SQLiteCpp.h>
#include <catch2/catch_test_macros.hpp>
#include <unistd.h>

#include <chrono>
#include <filesystem>
#include <string>
#include <system_error>

namespace {

namespace fs = std::filesystem;

/// A new, empty directory, removed with everything in it at the end.
class TempDir {
public:
    TempDir() {
        std::string name = (fs::temp_directory_path() / "ks-search-index-XXXXXX").string();
        if (::mkdtemp(name.data()) != nullptr) {
            path_ = name;
        }
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
    TempDir(TempDir&&) = delete;
    TempDir& operator=(TempDir&&) = delete;
    ~TempDir() {
        if (!path_.empty()) {
            std::error_code ignored;
            fs::remove_all(path_, ignored);
        }
    }

    [[nodiscard]] const fs::path& path() const noexcept { return path_; }

private:
    fs::path path_;
};

/// Inserts a file into folder `folder_id` at `path`, titled `title`, with a
/// track (track 1 must exist).
void insert_file(SQLite::Database& db, int folder_id, const std::string& path,
                 const std::string& title) {
    SQLite::Statement insert{
        db, "INSERT INTO files (folder_id, path, size, mtime_ns, ctime_ns, added_at, track_id, "
            "title, artist, album, album_artist, genre, comment, composer, remixer, label, "
            "grouping, year, track_number, bpm, initial_key) VALUES (?1, ?2, 1, 1, 1, 1, 1, ?3, "
            "'Daft Punk', 'Discovery', '', 'House', 'c', '', 'r', 'l', '', '', '', '', '')"};
    insert.bind(1, folder_id);
    insert.bind(2, path);
    insert.bind(3, title);
    insert.exec();
}

/// FTS5's own check that the index agrees with `files`; throws if it doesn't.
void check_integrity(SQLite::Database& db) {
    db.exec("INSERT INTO files_search (files_search, rank) VALUES ('integrity-check', 1)");
}

/// How many files the index finds for `match`.
long long matches(SQLite::Database& db, const std::string& match) {
    SQLite::Statement count{db, "SELECT count(*) FROM files_search WHERE files_search MATCH ?"};
    count.bind(1, match);
    REQUIRE(count.executeStep());
    return count.getColumn(0).getInt64();
}

long long count_schema(SQLite::Database& db, const std::string& type, const std::string& name) {
    SQLite::Statement count{db, "SELECT count(*) FROM sqlite_schema WHERE type = ? AND name = ?"};
    count.bind(1, type);
    count.bind(2, name);
    REQUIRE(count.executeStep());
    return count.getColumn(0).getInt64();
}

} // namespace

TEST_CASE("Search index: a new library has files_search and its triggers", "[library]") {
    const TempDir dir;
    REQUIRE(!dir.path().empty());
    auto writer = ks::library::open_writer(dir.path() / "library", true);
    REQUIRE(writer.has_value());
    CHECK(writer->schema_version() == ks::library::kSchemaVersion);
    CHECK(ks::library::kSchemaVersion >= 3);
    SQLite::Database& db = *writer->connection();

    CHECK(count_schema(db, "table", "files_search") == 1);
    CHECK(count_schema(db, "trigger", "files_search_insert") == 1);
    CHECK(count_schema(db, "trigger", "files_search_delete") == 1);
    CHECK(count_schema(db, "trigger", "files_search_update") == 1);
    check_integrity(db);
}

TEST_CASE("Search index: a version 2 library with files is migrated and indexed", "[library]") {
    const TempDir dir;
    REQUIRE(!dir.path().empty());
    const fs::path library = dir.path() / "library";
    {
        auto old = ks::library::open_writer(library, true, std::chrono::system_clock::now(),
                                            ks::library::migrations().first(2));
        REQUIRE(old.has_value());
        REQUIRE(old->schema_version() == 2);
        SQLite::Database& db = *old->connection();
        db.exec("INSERT INTO music_folders (id, path, added_at) VALUES (1, '/m', 1)");
        db.exec("INSERT INTO tracks (id, hash, hash_version, codec, sample_rate, channels, "
                "frames) VALUES (1, zeroblob(16), 2, 'mp3', 44100, 2, 1)");
        insert_file(db, 1, "a/one.mp3", "One More Time");
        insert_file(db, 1, "b/two.mp3", "Aerodynamic");
    }

    auto writer = ks::library::open_writer(library, true);
    REQUIRE(writer.has_value());
    CHECK(writer->schema_version() == ks::library::kSchemaVersion);
    SQLite::Database& db = *writer->connection();
    check_integrity(db);
    CHECK(matches(db, "aerodynamic") == 1);
    CHECK(matches(db, "punk") == 2);
    CHECK(matches(db, "path : one") == 1);
}

TEST_CASE("Search index: the triggers keep the index in step with files", "[library]") {
    const TempDir dir;
    REQUIRE(!dir.path().empty());
    auto writer = ks::library::open_writer(dir.path() / "library", true);
    REQUIRE(writer.has_value());
    SQLite::Database& db = *writer->connection();

    db.exec("INSERT INTO music_folders (id, path, added_at) VALUES (1, '/gone', 1), "
            "(2, '/kept', 1)");
    db.exec("INSERT INTO tracks (id, hash, hash_version, codec, sample_rate, channels, frames) "
            "VALUES (1, zeroblob(16), 2, 'mp3', 44100, 2, 1)");

    // Insert.
    insert_file(db, 1, "x/alpha.mp3", "Alpha");
    insert_file(db, 1, "x/beta.mp3", "Beta");
    insert_file(db, 2, "y/gamma.mp3", "Gamma");
    check_integrity(db);
    CHECK(matches(db, "alpha") == 1);

    // An update of a tag.
    db.exec("UPDATE files SET title = 'Delta' WHERE path = 'x/alpha.mp3'");
    check_integrity(db);
    CHECK(matches(db, "title : alpha") == 0);
    CHECK(matches(db, "delta") == 1);

    // An update of the path.
    db.exec("UPDATE files SET path = 'z/epsilon.mp3' WHERE path = 'x/beta.mp3'");
    check_integrity(db);
    CHECK(matches(db, "path : beta") == 0);
    CHECK(matches(db, "epsilon") == 1);

    // An update of a column the index doesn't hold.
    db.exec("UPDATE files SET size = 2, bpm = '128' WHERE path = 'y/gamma.mp3'");
    check_integrity(db);

    // A delete.
    db.exec("DELETE FROM files WHERE path = 'y/gamma.mp3'");
    check_integrity(db);
    CHECK(matches(db, "gamma") == 0);

    // A music folder's removal cascades to its files, through the triggers.
    insert_file(db, 2, "y/zeta.mp3", "Zeta");
    const auto removed = ks::library::remove_music_folder(*writer, "/gone");
    REQUIRE(removed.has_value());
    check_integrity(db);
    CHECK(matches(db, "delta") == 0);
    CHECK(matches(db, "epsilon") == 0);
    CHECK(matches(db, "punk") == 1);
}
