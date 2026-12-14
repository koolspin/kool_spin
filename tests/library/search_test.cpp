// SPDX-License-Identifier: GPL-3.0-or-later
// search() (specs/search/spec.md requirements 3 to 13), for what the
// acceptance tests don't reach directly: a limit equal to the matches, the
// refusals made before the database is read, the files read as list_files()
// reads them, and SQLite's errors.

#include <ks/library/search.h>

#include <ks/library/database.h>
#include <ks/library/files.h>

#include <SQLiteCpp/SQLiteCpp.h>
#include <catch2/catch_test_macros.hpp>
#include <unistd.h>

#include <cstddef>
#include <filesystem>
#include <string>
#include <system_error>
#include <utility>

namespace {

namespace fs = std::filesystem;

/// A new, empty directory, removed with everything in it at the end.
class TempDir {
public:
    TempDir() {
        std::string name = (fs::temp_directory_path() / "ks-search-XXXXXX").string();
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

/// Inserts a file into music folder 1 at `path`, by `artist`, titled
/// `title`, with track 1, or refused if `refused`.
void insert_file(SQLite::Database& db, const std::string& path, const std::string& artist,
                 const std::string& title, bool refused = false) {
    SQLite::Statement insert{
        db, "INSERT INTO files (folder_id, path, size, mtime_ns, ctime_ns, added_at, track_id, "
            "refused, title, artist, album, album_artist, genre, comment, composer, remixer, "
            "label, grouping, year, track_number, bpm, initial_key) VALUES (1, ?1, 10, 20, 30, "
            "40, ?2, ?3, ?4, ?5, 'Album', 'AA', 'House', 'note', 'Comp', 'Rmx', 'Lbl', 'Grp', "
            "'2001', '3', '128', '8A')"};
    insert.bind(1, path);
    if (refused) {
        insert.bind(2);
        insert.bind(3, "not audio");
    } else {
        insert.bind(2, 1);
        insert.bind(3);
    }
    insert.bind(4, title);
    insert.bind(5, artist);
    insert.exec();
}

/// A library at version 3 with music folder 1 (`/m`) and track 1.
ks::library::Database new_library(const fs::path& library) {
    auto writer = ks::library::open_writer(library, true);
    REQUIRE(writer.has_value());
    SQLite::Database& db = *writer->connection();
    db.exec("INSERT INTO music_folders (id, path, added_at) VALUES (1, '/m', 1)");
    db.exec("INSERT INTO tracks (id, hash, hash_version, codec, sample_rate, channels, frames) "
            "VALUES (1, zeroblob(16), 2, 'mp3', 44100, 2, 1)");
    return std::move(*writer);
}

} // namespace

TEST_CASE("search(): a limit equal to the matches says none more matched", "[library]") {
    const TempDir dir;
    REQUIRE(!dir.path().empty());
    ks::library::Database writer = new_library(dir.path() / "library");
    SQLite::Database& db = *writer.connection();
    insert_file(db, "a.mp3", "Alpha", "One");
    insert_file(db, "b.mp3", "Beta", "One");
    insert_file(db, "c.mp3", "Gamma", "One");
    insert_file(db, "d.mp3", "Delta", "Two");

    const auto three = ks::library::search(writer, "one", 3);
    REQUIRE(three.has_value());
    CHECK(three->files.size() == 3);
    CHECK_FALSE(three->more);
    CHECK(three->steps > 0);

    const auto two = ks::library::search(writer, "one", 2);
    REQUIRE(two.has_value());
    REQUIRE(two->files.size() == 2);
    CHECK(two->more);
    CHECK(two->files[0].tags == three->files[0].tags);
    CHECK(two->files[1].tags == three->files[1].tags);

    const auto everything = ks::library::search(writer, "", 4);
    REQUIRE(everything.has_value());
    CHECK(everything->files.size() == 4);
    CHECK_FALSE(everything->more);
}

TEST_CASE("search(): a file is read with every column, as list_files() reads it", "[library]") {
    const TempDir dir;
    REQUIRE(!dir.path().empty());
    ks::library::Database writer = new_library(dir.path() / "library");
    SQLite::Database& db = *writer.connection();
    insert_file(db, "x/found.mp3", "Artist", "Found");
    insert_file(db, "x/refused.mp3", "Artist", "Refused", true);
    db.exec("UPDATE files SET missing_since = 5 WHERE path = 'x/refused.mp3'");

    const auto listing = ks::library::list_files(writer);
    REQUIRE(listing.has_value());
    REQUIRE(listing->files.size() == 2);

    const auto results = ks::library::search(writer, "artist");
    REQUIRE(results.has_value());
    REQUIRE(results->files.size() == 1);
    CHECK(results->files[0] == listing->files[0]);
    CHECK(results->files[0].folder == "/m");
    CHECK(results->files[0].path == "x/found.mp3");
}

TEST_CASE("search(): a bad limit or query is refused before the library is read", "[library]") {
    const TempDir dir;
    REQUIRE(!dir.path().empty());
    const fs::path library = dir.path() / "library";
    const auto reader = ks::library::open_reader(library, true);
    REQUIRE(reader.has_value());

    for (const std::size_t limit : {std::size_t{0}, ks::library::kMaxSearchLimit + 1}) {
        CAPTURE(limit);
        const auto refused = ks::library::search(*reader, "x", limit);
        REQUIRE_FALSE(refused.has_value());
        CHECK(refused.error().error == ks::library::SearchError::BadQuery);
        CHECK_FALSE(refused.error().message.empty());
    }
    const auto too_long =
        ks::library::search(*reader, std::string(ks::library::kMaxSearchQuerySize + 1, 'a'));
    REQUIRE_FALSE(too_long.has_value());
    CHECK(too_long.error().error == ks::library::SearchError::BadQuery);
    const auto invalid = ks::library::search(*reader, "\xC3\x28");
    REQUIRE_FALSE(invalid.has_value());
    CHECK(invalid.error().error == ks::library::SearchError::BadQuery);

    // A library that doesn't exist has nothing to find, and isn't created.
    const auto none = ks::library::search(*reader, "x", 1);
    REQUIRE(none.has_value());
    CHECK(none->files.empty());
    CHECK_FALSE(none->more);
    CHECK_FALSE(fs::exists(library));
}

TEST_CASE("search(): SQLite's errors are SearchError::Database", "[library]") {
    const TempDir dir;
    REQUIRE(!dir.path().empty());
    ks::library::Database writer = new_library(dir.path() / "library");
    SQLite::Database& db = *writer.connection();
    insert_file(db, "a.mp3", "Alpha", "One");
    db.exec("DROP TRIGGER files_search_insert");
    db.exec("DROP TRIGGER files_search_delete");
    db.exec("DROP TRIGGER files_search_update");
    db.exec("DROP TABLE files_search");

    const auto failed = ks::library::search(writer, "one");
    REQUIRE_FALSE(failed.has_value());
    CHECK(failed.error().error == ks::library::SearchError::Database);
    CHECK(failed.error().message.find('\n') == std::string::npos);
    CHECK_FALSE(failed.error().message.empty());
}
