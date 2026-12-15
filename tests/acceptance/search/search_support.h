// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Helpers for the acceptance tests of specs/search/spec.md: a library whose
// rows the tests write directly, as the scanner would have, searching it,
// and checking that the index agrees with the files. Built on the
// library-core tests' helpers (library_support.h).

#include <ks/ipc/messages.h>
#include <ks/library/database.h>
#include <ks/library/files.h>
#include <ks/library/folders.h>
#include <ks/library/paths.h>
#include <ks/library/search.h>

#include "library_support.h"
#include <SQLiteCpp/SQLiteCpp.h>
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <expected>
#include <filesystem>
#include <map>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ks::search::test {

namespace fs = std::filesystem;
using namespace std::chrono_literals;
using library_core::test::at;
using library_core::test::kT0;
using library_core::test::make_folder;
using library_core::test::TempDir;

/// What a file's row holds. Only the fields searches look at are named.
struct Row {
    /// The music folder's name, beside the library.
    std::string folder = "music";
    // The initializers let a test name only the fields it sets, in a
    // designated initializer, which -Wmissing-designated-field-initializers
    // otherwise refuses.
    // NOLINTBEGIN(readability-redundant-member-init)
    /// Relative to the music folder.
    std::string path{};
    std::string title{};
    std::string artist{};
    std::string album{};
    std::string genre{};
    std::string comment{};
    std::string remixer{};
    std::string label{};
    std::string bpm{};
    std::string key{};
    // NOLINTEND(readability-redundant-member-init)
    /// A missing file has `missing_since`; a refused one has a refusal, no
    /// track, and no tags, as the scanner writes them.
    enum class State : std::uint8_t { Present, Missing, Refused } state = State::Present;
};

/// The tags of `row`, indexed by ipc::TagField.
inline std::array<std::string, ipc::kTagFieldCount> tags_of(const Row& row) {
    using ipc::TagField;
    std::array<std::string, ipc::kTagFieldCount> tags{};
    if (row.state == Row::State::Refused) {
        return tags;
    }
    const auto set = [&](TagField field, const std::string& value) {
        std::span{tags}[static_cast<std::size_t>(field)] = value;
    };
    set(TagField::Title, row.title);
    set(TagField::Artist, row.artist);
    set(TagField::Album, row.album);
    set(TagField::Genre, row.genre);
    set(TagField::Comment, row.comment);
    set(TagField::Remixer, row.remixer);
    set(TagField::Label, row.label);
    set(TagField::Bpm, row.bpm);
    set(TagField::Key, row.key);
    return tags;
}

/// The problem FTS5's `integrity-check` finds in `files_search`, with `rank`
/// 1 so that it compares the index with `files`; empty if there's none.
inline std::string index_problem(const fs::path& database) {
    try {
        SQLite::Database db{database.string(), SQLite::OPEN_READWRITE};
        db.exec("INSERT INTO files_search (files_search, rank) VALUES ('integrity-check', 1)");
        return {};
    } catch (const std::exception& e) {
        return e.what();
    }
}

/// What a search of the library in `library` for `query` found, through a
/// reader; the search must succeed.
inline library::SearchResults found_in(const fs::path& library, std::string_view query,
                                       std::size_t limit = library::kDefaultSearchLimit) {
    const std::expected<library::Database, library::OpenFailure> db =
        library::open_reader(library, true, at(kT0));
    CAPTURE(db ? std::string{} : db.error().message);
    REQUIRE(db.has_value());
    std::expected<library::SearchResults, library::SearchFailure> results =
        library::search(*db, query, limit);
    CAPTURE(query, limit);
    CAPTURE(results ? std::string{} : results.error().message);
    REQUIRE(results.has_value());
    return std::move(*results);
}

/// The paths of the files that a search of `library` for `query` found.
inline std::set<std::string> paths_found_in(const fs::path& library, std::string_view query) {
    std::set<std::string> out;
    for (const library::File& file : found_in(library, query).files) {
        out.insert(file.path);
    }
    return out;
}

/// A library in a temporary directory, with music folders beside it, whose
/// rows the tests write directly.
class SearchLibrary {
public:
    SearchLibrary() { make_folder(scratch()); }

    [[nodiscard]] const fs::path& dir() const noexcept { return dir_.path(); }
    [[nodiscard]] fs::path library() const { return dir() / "library"; }
    [[nodiscard]] fs::path database() const { return library() / library::kDatabaseName; }
    [[nodiscard]] fs::path scratch() const { return dir() / "scratch"; }
    [[nodiscard]] fs::path folder(const std::string& name) const { return dir() / name; }

    /// The library, opened by a writer.
    [[nodiscard]] library::Database writer() const {
        std::expected<library::Database, library::OpenFailure> db =
            library::open_writer(library(), true, at(kT0));
        CAPTURE(db ? std::string{} : db.error().message);
        REQUIRE(db.has_value());
        return std::move(*db);
    }

    /// Writes `rows`, adding their music folders if they're new. Returns
    /// their files' IDs, in order.
    std::vector<std::int64_t> add(const std::vector<Row>& rows) {
        library::Database db = writer();
        SQLite::Database& connection = *db.connection();
        std::vector<std::int64_t> ids;
        ids.reserve(rows.size());
        for (const Row& row : rows) {
            ids.push_back(insert(db, connection, row));
        }
        return ids;
    }

    std::int64_t add(const Row& row) { return add(std::vector<Row>{row}).front(); }

    /// Runs `sql` as a writer.
    void exec(const std::string& sql) const {
        library::Database db = writer();
        db.connection()->exec(sql);
    }

    /// Searches for `query`, through a reader.
    [[nodiscard]] std::expected<library::SearchResults, library::SearchFailure>
    find(std::string_view query, std::size_t limit = library::kDefaultSearchLimit) const {
        const std::expected<library::Database, library::OpenFailure> db =
            library::open_reader(library(), true, at(kT0));
        CAPTURE(db ? std::string{} : db.error().message);
        REQUIRE(db.has_value());
        return library::search(*db, query, limit);
    }

    /// What a search for `query` found, which must succeed.
    [[nodiscard]] library::SearchResults
    found(std::string_view query, std::size_t limit = library::kDefaultSearchLimit) const {
        return found_in(library(), query, limit);
    }

    /// The paths of the files a search for `query` found, as a set.
    [[nodiscard]] std::set<std::string> paths(std::string_view query) const {
        return paths_found_in(library(), query);
    }

    /// The paths of the files a search for `query` found, in order.
    [[nodiscard]] std::vector<std::string>
    ordered(std::string_view query, std::size_t limit = library::kDefaultSearchLimit) const {
        std::vector<std::string> out;
        for (const library::File& file : found(query, limit).files) {
            out.push_back(file.path);
        }
        return out;
    }

private:
    std::int64_t folder_id(library::Database& db, SQLite::Database& connection,
                           const std::string& name) {
        if (const auto known = folders_.find(name); known != folders_.end()) {
            return known->second;
        }
        const fs::path path = folder(name);
        make_folder(path);
        REQUIRE(library::add_music_folder(db, path, at(kT0)).has_value());
        SQLite::Statement query{connection, "SELECT id FROM music_folders WHERE path = ?"};
        query.bind(1, path.string());
        REQUIRE(query.executeStep());
        const std::int64_t id = query.getColumn(0).getInt64();
        folders_.emplace(name, id);
        return id;
    }

    std::int64_t insert(library::Database& db, SQLite::Database& connection, const Row& row) {
        const std::int64_t folder = folder_id(db, connection, row.folder);
        std::optional<std::int64_t> track;
        if (row.state != Row::State::Refused) {
            std::array<std::uint8_t, 16> hash{};
            ++tracks_;
            for (std::size_t byte = 0; byte < 8; ++byte) {
                std::span{hash}[15 - byte] = static_cast<std::uint8_t>(tracks_ >> (8U * byte));
            }
            SQLite::Statement insert_track{
                connection, "INSERT INTO tracks (hash, hash_version, codec, sample_rate, "
                            "channels, frames) VALUES (?, 2, 'mp3', 44100, 2, 441000)"};
            insert_track.bind(1, hash.data(), static_cast<int>(hash.size()));
            insert_track.exec();
            track = connection.getLastInsertRowid();
        }
        SQLite::Statement insert_file{
            connection,
            "INSERT INTO files (folder_id, path, size, mtime_ns, ctime_ns, added_at, "
            "missing_since, track_id, refused, title, artist, album, album_artist, genre, "
            "comment, composer, remixer, label, grouping, year, track_number, bpm, initial_key) "
            "VALUES (?, ?, 1000, 1, 1, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)"};
        const std::int64_t added = kT0.time_since_epoch().count();
        insert_file.bind(1, folder);
        insert_file.bind(2, row.path);
        insert_file.bind(3, added);
        if (row.state == Row::State::Missing) {
            insert_file.bind(4, added);
        } else {
            insert_file.bind(4);
        }
        if (track) {
            insert_file.bind(5, *track);
            insert_file.bind(6);
        } else {
            insert_file.bind(5);
            insert_file.bind(6, "refused for the test");
        }
        int column = 7;
        for (const std::string& tag : tags_of(row)) {
            insert_file.bind(column, tag);
            ++column;
        }
        insert_file.exec();
        return connection.getLastInsertRowid();
    }

    TempDir dir_;
    std::map<std::string, std::int64_t> folders_;
    std::uint64_t tracks_ = 0;
};

/// Rows each with only a path and a title, in the music folder `music`.
inline std::vector<Row> titled(const std::vector<std::pair<std::string, std::string>>& rows) {
    std::vector<Row> out;
    out.reserve(rows.size());
    for (const auto& [path, title] : rows) {
        out.push_back(Row{.path = path, .title = title});
    }
    return out;
}

} // namespace ks::search::test
