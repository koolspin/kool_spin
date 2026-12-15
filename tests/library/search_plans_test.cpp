// SPDX-License-Identifier: GPL-3.0-or-later
// search()'s two plans (specs/search/plan.md, task 6): the walk of
// `files_by_order` and the join from the matches give the same files in the
// same order, ties included, and each statement uses the index it should.

#include "search_plans.h"

#include <ks/ipc/messages.h>
#include <ks/library/database.h>
#include <ks/library/files.h>
#include <ks/library/search.h>

#include <SQLiteCpp/SQLiteCpp.h>
#include <catch2/catch_test_macros.hpp>
#include <unistd.h>

#include <array>
#include <cstddef>
#include <filesystem>
#include <format>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace {

namespace fs = std::filesystem;
using ks::library::detail::Plan;

constexpr auto kArtist = static_cast<std::size_t>(ks::ipc::TagField::Artist);
constexpr auto kTitle = static_cast<std::size_t>(ks::ipc::TagField::Title);

/// A new, empty directory, removed with everything in it at the end.
class TempDir {
public:
    TempDir() {
        std::string name = (fs::temp_directory_path() / "ks-search-plans-XXXXXX").string();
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

/// Inserts a file into music folder `folder` at `path`, with `artist` and
/// `title`, the album `Common`, and track 1; refused if `refused`.
void insert_file(SQLite::Database& db, int folder, const std::string& path,
                 const std::string& artist, const std::string& title, bool refused = false) {
    SQLite::Statement insert{
        db, "INSERT INTO files (folder_id, path, size, mtime_ns, ctime_ns, added_at, track_id, "
            "refused, title, artist, album, album_artist, genre, comment, composer, remixer, "
            "label, grouping, year, track_number, bpm, initial_key) VALUES (?1, ?2, 10, 20, 30, "
            "40, ?3, ?4, ?5, ?6, 'Common', '', '', '', '', '', '', '', '', '', '', '')"};
    insert.bind(1, folder);
    insert.bind(2, path);
    if (refused) {
        insert.bind(3);
        insert.bind(4, "not audio");
    } else {
        insert.bind(3, 1);
        insert.bind(4);
    }
    insert.bind(5, title);
    insert.bind(6, artist);
    insert.exec();
}

/// A library full of ties on the leading sort keys: equal artists and
/// titles in two music folders and at two paths in each, empty artists and
/// titles, and artists and titles that differ only in case; and a refused
/// file and a missing one, which neither plan returns.
ks::library::Database tied_library(const fs::path& library) {
    auto writer = ks::library::open_writer(library, true);
    REQUIRE(writer.has_value());
    SQLite::Database& db = *writer->connection();
    // Folder 2's path sorts before folder 1's, so ids and order differ.
    db.exec("INSERT INTO music_folders (id, path, added_at) VALUES (1, '/n', 1), (2, '/m', 1)");
    db.exec("INSERT INTO tracks (id, hash, hash_version, codec, sample_rate, channels, frames) "
            "VALUES (1, zeroblob(16), 2, 'mp3', 44100, 2, 1)");
    constexpr std::array<std::string_view, 5> kArtists{"", "alpha", "Alpha", "ALPHA", "Beta"};
    constexpr std::array<std::string_view, 4> kTitles{"", "One", "one", "Two"};
    constexpr std::array<std::string_view, 2> kNames{"b.mp3", "a.mp3"};
    SQLite::Transaction transaction{db};
    int number = 0;
    for (const int folder : {1, 2}) {
        for (const std::string_view artist : kArtists) {
            for (const std::string_view title : kTitles) {
                for (const std::string_view name : kNames) {
                    // Equal paths across the folders; different ones within.
                    insert_file(db, folder, std::format("{}/{}", number % 40, name),
                                std::string{artist}, std::string{title});
                    ++number;
                }
            }
        }
    }
    insert_file(db, 1, "refused.mp3", "Alpha", "One", true);
    insert_file(db, 1, "missing.mp3", "Alpha", "One");
    db.exec("UPDATE files SET missing_since = 5 WHERE path = 'missing.mp3'");
    transaction.commit();
    return std::move(*writer);
}

/// The plan SQLite chooses for `sql`, every line's detail joined.
std::string query_plan(SQLite::Database& db, const std::string& sql) {
    SQLite::Statement explain{db, "EXPLAIN QUERY PLAN " + sql};
    std::string plan;
    while (explain.executeStep()) {
        plan += explain.getColumn(3).getString();
        plan += '\n';
    }
    return plan;
}

} // namespace

TEST_CASE("search(): the walk and the join give the same files, ties included", "[library]") {
    const TempDir dir;
    REQUIRE(!dir.path().empty());
    ks::library::Database writer = tied_library(dir.path() / "library");
    const SQLite::Database& db = *writer.connection();

    // Broad (every file), narrow (a quarter of them), a phrase, and nothing.
    for (const std::string_view query : {"common", "title:two", "alp one", "", "zzz"}) {
        for (const std::size_t limit : {std::size_t{1}, std::size_t{3}, std::size_t{1'000}}) {
            CAPTURE(query, limit);
            const auto walk = ks::library::detail::run_search(db, query, limit, Plan::Walk);
            const auto join = ks::library::detail::run_search(db, query, limit, Plan::Join);
            const auto chosen = ks::library::detail::run_search(db, query, limit, Plan::Chosen);
            CHECK(walk.files == join.files);
            CHECK(walk.more == join.more);
            CHECK(chosen.files == join.files);
            CHECK(chosen.more == join.more);
            for (const ks::library::File& file : walk.files) {
                CHECK(file.path != "refused.mp3");
                CHECK(file.path != "missing.mp3");
            }
        }
    }

    const auto all = ks::library::detail::run_search(db, "common", 1'000, Plan::Walk);
    CHECK(all.files.size() == 80);
    CHECK_FALSE(all.more);
    const auto narrow = ks::library::detail::run_search(db, "title:two", 1'000, Plan::Join);
    CHECK(narrow.files.size() == 20);
    // Requirement 10: empty artists last; equal artists by title, then by
    // the music folder's path and the file's path.
    REQUIRE(all.files.size() == 80);
    const ks::library::File& first = all.files.front();
    CHECK(first.tags[kArtist] == "alpha");
    CHECK(first.tags[kTitle] == "One");
    CHECK(first.folder == "/m");
    CHECK(first.path == "10/b.mp3");
    const ks::library::File& last = all.files.back();
    CHECK(last.tags[kArtist].empty());
    CHECK(last.tags[kTitle].empty());
    CHECK(last.folder == "/n");
    CHECK(last.path == "1/a.mp3");
}

TEST_CASE("search(): the walk uses files_by_order, and the join doesn't", "[library]") {
    const TempDir dir;
    REQUIRE(!dir.path().empty());
    ks::library::Database writer = tied_library(dir.path() / "library");
    SQLite::Database& db = *writer.connection();
    db.exec("ANALYZE");

    for (const bool match : {true, false}) {
        CAPTURE(match);
        const std::string walk = query_plan(db, ks::library::detail::search_sql(match, Plan::Walk));
        CAPTURE(walk);
        CHECK(walk.find("SCAN f USING INDEX files_by_order") != std::string::npos);
        // Only the ties on the index's keys are sorted.
        CHECK(walk.find("USE TEMP B-TREE FOR LAST 2 TERMS OF ORDER BY") != std::string::npos);
    }
    const std::string join = query_plan(db, ks::library::detail::search_sql(true, Plan::Join));
    CAPTURE(join);
    CHECK(join.find("files_by_order") == std::string::npos);
    // Driven from the matches, by rowid.
    CHECK(join.find("SEARCH f USING INTEGER PRIMARY KEY") != std::string::npos);
}
