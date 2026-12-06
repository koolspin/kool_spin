// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// Opening the library database: the writer's lock, identity and version,
/// backups, and migrations (ADR 0004 §1 and §6, specs/library-core/spec.md
/// requirements 5 to 19 and 28 to 30).

#include <SQLiteCpp/Database.h>
#include <sys/types.h>

#include <chrono>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace ks::library {

/// `PRAGMA application_id` of every kool_spin library: `KSPN`
/// (requirement 10).
inline constexpr std::uint32_t kApplicationId = 0x4B53504EU;

/// The schema version this program's migrations end at (requirement 11).
inline constexpr int kSchemaVersion = 1;

/// One migration: it takes a database from `version` - 1 to `version`
/// (requirement 12). `sql` is one or more statements, run in the migration's
/// transaction; it doesn't set `user_version` or `application_id`, which the
/// migration does itself.
struct Migration {
    int version = 0;
    std::string_view sql;
};

/// The program's own migrations: 1 to kSchemaVersion, in order.
[[nodiscard]] std::span<const Migration> migrations() noexcept;

/// Why a database couldn't be opened.
enum class OpenError : std::uint8_t {
    /// The library folder is missing a path, or the state folder's rules
    /// refuse it (requirement 5).
    Folder,
    /// Another process holds the writer's lock (requirement 7). `holder` has
    /// its process ID, if the lock file had one.
    Locked,
    /// A reader found an older version, and couldn't migrate it because
    /// another process holds the lock (requirement 9). `holder` as for
    /// Locked.
    NeedsUpgrade,
    /// `library.db` isn't a SQLite database (requirement 10).
    NotADatabase,
    /// It's someone else's: another `application_id`, or 0 with tables
    /// (requirement 10).
    NotOurs,
    /// Its version is newer than the last migration's (requirement 11).
    /// `version` has its version.
    Newer,
    /// The backup before a migration failed (requirement 18).
    Backup,
    /// A migration failed and was rolled back (requirement 12). `version`
    /// has the migration's number.
    Migration,
    /// Anything else: a file that can't be opened or created, or an error
    /// from SQLite.
    Database,
};

/// An error from opening, with what it's about.
struct OpenFailure {
    OpenError error = OpenError::Database;
    /// One line, without a `ks-library: ` prefix, that says what failed and
    /// why: the file, the migration, SQLite's message, or the folder's
    /// problem as ks::ipc::describe() gives it, naming `--library-dir`.
    std::string message;
    /// Locked and NeedsUpgrade: the lock holder's process ID, if known.
    std::optional<pid_t> holder;
    /// Newer: the database's version. Migration: the migration's number.
    std::optional<int> version;
};

/// What happened to the backup when a writer opened the database
/// (requirements 15 to 18).
enum class BackupOutcome : std::uint8_t {
    /// None was due.
    None,
    /// One was made.
    Made,
    /// One was due and failed; the database opened anyway, with a warning.
    Failed,
};

/// An open library database. Move-only. A writer's holds the writer's lock
/// until it's destroyed.
class Database {
public:
    Database(Database&&) noexcept;
    Database& operator=(Database&&) noexcept;
    Database(const Database&) = delete;
    Database& operator=(const Database&) = delete;
    ~Database();

    /// The connection, or nullptr for a reader of a library that doesn't
    /// exist yet: no folder, or no `library.db` (requirement 9), which is an
    /// empty library.
    [[nodiscard]] SQLite::Database* connection() noexcept;
    [[nodiscard]] const SQLite::Database* connection() const noexcept;

    /// True if it was opened by open_reader().
    [[nodiscard]] bool read_only() const noexcept;

    /// The schema version, after any migration; 0 for an empty library that
    /// a reader found.
    [[nodiscard]] int schema_version() const noexcept;

    /// Whether a backup was made when it opened. A reader's is Made if it
    /// migrated the database, and backed it up first.
    [[nodiscard]] BackupOutcome backup() const noexcept;

    /// The backup made, if one was.
    [[nodiscard]] const std::optional<std::filesystem::path>& backup_path() const noexcept;

    /// For a failed backup, the warning: one line, without a prefix.
    [[nodiscard]] const std::optional<std::string>& warning() const noexcept;

    struct State;

    /// For the implementation.
    explicit Database(std::unique_ptr<State> state) noexcept;

private:
    std::unique_ptr<State> state_;
};

/// Opens the library in `folder` as a writer (requirement 7): creates the
/// folder if it must, takes the lock, opens or creates `library.db`, checks
/// its identity and version, backs it up if one is due, applies the
/// migrations in `list` that it hasn't had, and sets the connection's
/// settings. `named` says whether `--library-dir` named the folder.
/// `now` dates a backup. `list` must be migrations 1 to n, in order; its
/// last is the version the program knows.
[[nodiscard]] std::expected<Database, OpenFailure>
open_writer(const std::filesystem::path& folder, bool named,
            std::chrono::system_clock::time_point now = std::chrono::system_clock::now(),
            std::span<const Migration> list = migrations());

/// Opens the library in `folder` read-only (requirement 9), creating
/// nothing; a database at an older version than `list`'s last is migrated
/// first through open_writer(), with `now`.
[[nodiscard]] std::expected<Database, OpenFailure>
open_reader(const std::filesystem::path& folder, bool named,
            std::chrono::system_clock::time_point now = std::chrono::system_clock::now(),
            std::span<const Migration> list = migrations());

} // namespace ks::library
