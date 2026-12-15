// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// Private to ks::library: reading rows of `files`, joined to their music
/// folders, into Files. list_files() and search() both select kFileColumns
/// and read each row with read_file(), so the two can't drift.
///
/// The statements are SQLite's own, through Statement, because SQLiteCpp's
/// Statement doesn't expose its `sqlite3_stmt`, which search() needs for
/// `sqlite3_stmt_status()` (specs/search/spec.md requirement 12).

#include <ks/library/files.h>

#include <SQLiteCpp/Database.h>
#include <sqlite3.h>

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>

namespace ks::library::detail {

/// The columns read_file() reads, in its order, for a statement's select
/// list: `files AS f` joined to `music_folders AS mf`.
inline constexpr std::string_view kFileColumns =
    "f.id, f.folder_id, mf.path, f.path, f.size, f.mtime_ns, f.ctime_ns, "
    "f.added_at, f.missing_since, f.track_id, f.refused, f.title, f.artist, f.album, "
    "f.album_artist, f.genre, f.comment, f.composer, f.remixer, f.label, f.grouping, "
    "f.year, f.track_number, f.bpm, f.initial_key";

/// A prepared statement on a connection. Every member throws
/// SQLite::Exception on SQLite's errors.
class Statement {
public:
    Statement(const SQLite::Database& db, const std::string& sql);

    /// Binds `text` to parameter `index` (from 1), copied.
    void bind(int index, const std::string& text);
    /// Binds `value` to parameter `index` (from 1).
    void bind(int index, std::int64_t value);

    /// Steps the statement: true while it has a row.
    [[nodiscard]] bool step();

    /// The current row's column `index`, from 0.
    [[nodiscard]] std::int64_t int64(int index) const noexcept;
    /// The current row's column `index` as text, from 0: empty for NULL.
    [[nodiscard]] std::string_view text(int index) const noexcept;
    [[nodiscard]] bool is_null(int index) const noexcept;

    /// The virtual machine's steps the statement has taken
    /// (`SQLITE_STMTSTATUS_VM_STEP`).
    [[nodiscard]] std::int64_t steps() const noexcept;

private:
    struct Finalize {
        void operator()(sqlite3_stmt* statement) const noexcept;
    };

    sqlite3* db_;
    std::unique_ptr<sqlite3_stmt, Finalize> statement_;
};

/// The current row of `statement`, which selects kFileColumns first.
[[nodiscard]] File read_file(const Statement& statement);

} // namespace ks::library::detail
