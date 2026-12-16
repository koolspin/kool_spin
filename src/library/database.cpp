// SPDX-License-Identifier: GPL-3.0-or-later
// Opening the library database (specs/library-core/spec.md requirements 5 to
// 19).

#include <ks/library/database.h>

#include <ks/ipc/runtime_dir.h>
#include <ks/ipc/state_dir.h>
#include <ks/library/paths.h>

#include "backups.h"
#include "open.h"
#include <SQLiteCpp/Database.h>
#include <SQLiteCpp/Exception.h>
#include <sqlite3.h>
#include <sys/types.h>

#include <array>
#include <chrono>
#include <expected>
#include <filesystem>
#include <format>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <system_error>
#include <utility>

namespace ks::library {

namespace {

// Requirement 13.
constexpr std::array kMigrations{
    Migration{.version = 1,
              .sql = "CREATE TABLE music_folders (\n"
                     "    id       INTEGER PRIMARY KEY,\n"
                     "    path     TEXT NOT NULL UNIQUE,\n"
                     "    added_at INTEGER NOT NULL\n"
                     ") STRICT;\n"},
    // specs/scanner/spec.md requirement 1.
    Migration{.version = 2,
              .sql = "ALTER TABLE music_folders ADD COLUMN scanned_at INTEGER;\n"
                     "\n"
                     "CREATE TABLE tracks (\n"
                     "    id           INTEGER PRIMARY KEY,\n"
                     "    hash         BLOB NOT NULL CHECK (length(hash) = 16),\n"
                     "    hash_version INTEGER NOT NULL CHECK (hash_version > 0),\n"
                     "    codec        TEXT NOT NULL,\n"
                     "    sample_rate  INTEGER NOT NULL,\n"
                     "    channels     INTEGER NOT NULL,\n"
                     "    frames       INTEGER NOT NULL,\n"
                     "    UNIQUE (hash_version, hash)\n"
                     ") STRICT;\n"
                     "\n"
                     "CREATE TABLE files (\n"
                     "    id            INTEGER PRIMARY KEY,\n"
                     "    folder_id     INTEGER NOT NULL REFERENCES music_folders (id) "
                     "ON DELETE CASCADE,\n"
                     "    path          TEXT NOT NULL,\n"
                     "    size          INTEGER NOT NULL,\n"
                     "    mtime_ns      INTEGER NOT NULL,\n"
                     "    ctime_ns      INTEGER NOT NULL,\n"
                     "    added_at      INTEGER NOT NULL,\n"
                     "    missing_since INTEGER,\n"
                     "    track_id      INTEGER REFERENCES tracks (id),\n"
                     "    refused       TEXT,\n"
                     "    title         TEXT NOT NULL,\n"
                     "    artist        TEXT NOT NULL,\n"
                     "    album         TEXT NOT NULL,\n"
                     "    album_artist  TEXT NOT NULL,\n"
                     "    genre         TEXT NOT NULL,\n"
                     "    comment       TEXT NOT NULL,\n"
                     "    composer      TEXT NOT NULL,\n"
                     "    remixer       TEXT NOT NULL,\n"
                     "    label         TEXT NOT NULL,\n"
                     "    grouping      TEXT NOT NULL,\n"
                     "    year          TEXT NOT NULL,\n"
                     "    track_number  TEXT NOT NULL,\n"
                     "    bpm           TEXT NOT NULL,\n"
                     "    initial_key   TEXT NOT NULL,\n"
                     "    UNIQUE (folder_id, path),\n"
                     "    CHECK ((track_id IS NULL) = (refused IS NOT NULL))\n"
                     ") STRICT;\n"
                     "\n"
                     "CREATE INDEX files_by_track ON files (track_id);\n"},
    // specs/search/spec.md requirement 1, verbatim, and the index in
    // requirement 10's order that search()'s walk reads, which requirement 1
    // allows (specs/search/plan.md, task 6).
    Migration{
        .version = 3,
        .sql =
            "CREATE VIRTUAL TABLE files_search USING fts5 (\n"
            "    title, artist, album, genre, comment, remixer, label, path,\n"
            "    content = 'files',\n"
            "    content_rowid = 'id',\n"
            "    tokenize = 'unicode61 remove_diacritics 2',\n"
            "    prefix = '1 2 3'\n"
            ");\n"
            "\n"
            "INSERT INTO files_search (files_search) VALUES ('rebuild');\n"
            "\n"
            "CREATE TRIGGER files_search_insert AFTER INSERT ON files BEGIN\n"
            "    INSERT INTO files_search (rowid, title, artist, album, genre, comment, remixer, "
            "label, path)\n"
            "    VALUES (new.id, new.title, new.artist, new.album, new.genre, new.comment, "
            "new.remixer, new.label, new.path);\n"
            "END;\n"
            "\n"
            "CREATE TRIGGER files_search_delete AFTER DELETE ON files BEGIN\n"
            "    INSERT INTO files_search (files_search, rowid, title, artist, album, genre, "
            "comment, remixer, label, path)\n"
            "    VALUES ('delete', old.id, old.title, old.artist, old.album, old.genre, "
            "old.comment, old.remixer, old.label, old.path);\n"
            "END;\n"
            "\n"
            "CREATE TRIGGER files_search_update\n"
            "AFTER UPDATE OF title, artist, album, genre, comment, remixer, label, path ON files "
            "BEGIN\n"
            "    INSERT INTO files_search (files_search, rowid, title, artist, album, genre, "
            "comment, remixer, label, path)\n"
            "    VALUES ('delete', old.id, old.title, old.artist, old.album, old.genre, "
            "old.comment, old.remixer, old.label, old.path);\n"
            "    INSERT INTO files_search (rowid, title, artist, album, genre, comment, remixer, "
            "label, path)\n"
            "    VALUES (new.id, new.title, new.artist, new.album, new.genre, new.comment, "
            "new.remixer, new.label, new.path);\n"
            "END;\n"
            "\n"
            "CREATE INDEX files_by_order ON files (\n"
            "    artist = '', artist COLLATE NOCASE, title = '', title COLLATE NOCASE\n"
            ");\n"},
    Migration{.version = 4,
              .sql =
                  "CREATE TABLE analyses (\n"
                  "    track_id         INTEGER PRIMARY KEY REFERENCES tracks (id) ON DELETE "
                  "CASCADE,\n"
                  "    beats_version    INTEGER NOT NULL CHECK (beats_version > 0),\n"
                  "    loudness_version INTEGER NOT NULL CHECK (loudness_version > 0),\n"
                  "    waveform_version INTEGER NOT NULL CHECK (waveform_version > 0),\n"
                  "    analyzed_at      INTEGER NOT NULL,\n"
                  "    refused          TEXT,\n"
                  "    sample_rate      INTEGER,\n"
                  "    frames           INTEGER,\n"
                  "    bpm              REAL,\n"
                  "    first_beat       REAL,\n"
                  "    beats            INTEGER,\n"
                  "    integrated       REAL,\n"
                  "    loudness_range   REAL,\n"
                  "    true_peak        REAL,\n"
                  "    points           INTEGER,\n"
                  "    CHECK ((bpm IS NULL) = (first_beat IS NULL)),\n"
                  "    CHECK (CASE WHEN refused IS NULL\n"
                  "                THEN sample_rate IS NOT NULL AND frames IS NOT NULL AND beats "
                  "IS NOT NULL\n"
                  "                     AND loudness_range IS NOT NULL AND points IS NOT NULL\n"
                  "                ELSE sample_rate IS NULL AND frames IS NULL AND bpm IS NULL "
                  "AND beats IS NULL\n"
                  "                     AND integrated IS NULL AND loudness_range IS NULL AND "
                  "true_peak IS NULL\n"
                  "                     AND points IS NULL\n"
                  "           END)\n"
                  ") STRICT;\n"},
};

/// Requirement 8: a writer and a reader that meet in a checkpoint wait.
constexpr int kBusyTimeoutMs = 5000;

OpenFailure failure(OpenError error, std::string message) {
    return OpenFailure{.error = error, .message = std::move(message), .holder = {}, .version = {}};
}

/// Steps 1 and 2 of requirement 7: the library folder, then the lock.
std::expected<ipc::LockFile, OpenFailure> open_folder_and_lock(const std::filesystem::path& folder,
                                                               bool named) {
    if (folder.empty()) {
        return std::unexpected{failure(OpenError::Folder, "no library folder")};
    }
    if (const auto opened = ipc::open_state_directory(folder, named); !opened) {
        return std::unexpected{failure(
            OpenError::Folder, std::format("library folder {}: {}", folder.string(),
                                           ipc::describe(opened.error(), "--library-dir")))};
    }
    auto lock = ipc::LockFile::acquire(folder, kLockName);
    if (!lock) {
        const std::filesystem::path file = folder / (std::string{kLockName} + ".lock");
        if (lock.error().error == std::errc::resource_unavailable_try_again) {
            const std::optional<pid_t> holder = lock.error().holder;
            OpenFailure locked =
                failure(OpenError::Locked,
                        holder ? std::format("the library in {} is in use by process {}",
                                             folder.string(), *holder)
                               : std::format("the library in {} is in use by another process",
                                             folder.string()));
            locked.holder = holder;
            return std::unexpected{std::move(locked)};
        }
        return std::unexpected{
            failure(OpenError::Database,
                    std::format("can't lock {}: {}", file.string(), lock.error().error.message()))};
    }
    return std::move(*lock);
}

/// Whether `list` is migrations 1 to n, in order, with n at least 1.
bool well_formed(std::span<const Migration> list) noexcept {
    int expected = 1;
    for (const Migration& migration : list) {
        if (migration.version != expected) {
            return false;
        }
        ++expected;
    }
    return !list.empty();
}

/// Rolls back the connection's open transaction, if it has one. SQLite may
/// already have rolled it back itself after some errors.
void roll_back(SQLite::Database& db) noexcept {
    if (::sqlite3_get_autocommit(db.getHandle()) != 0) {
        return;
    }
    // If this fails, nothing more can be done here: closing the connection
    // rolls the transaction back.
    static_cast<void>(db.tryExec("ROLLBACK"));
}

/// Step 6 of requirement 7 (requirement 12): each migration in `list` above
/// `from`, in a transaction of its own.
std::expected<void, OpenFailure> migrate(SQLite::Database& db, const std::filesystem::path& file,
                                         int from, std::span<const Migration> list) {
    for (const Migration& migration : list) {
        if (migration.version <= from) {
            continue;
        }
        try {
            db.exec("BEGIN IMMEDIATE");
            db.exec(std::string{migration.sql});
            db.exec(std::format("PRAGMA user_version = {}", migration.version));
            if (migration.version == 1) {
                db.exec(std::format("PRAGMA application_id = {}", kApplicationId));
            }
            db.exec("COMMIT");
        } catch (const SQLite::Exception& exception) {
            roll_back(db);
            OpenFailure failed = failure(
                OpenError::Migration,
                std::format("migration {} of {} failed, and was rolled back to version {}: {}",
                            migration.version, file.string(), migration.version - 1,
                            exception.what()));
            failed.version = migration.version;
            return std::unexpected{std::move(failed)};
        }
    }
    return {};
}

/// Step 7 of requirement 7: the connection's settings (requirement 8).
std::expected<void, OpenFailure> configure(SQLite::Database& db,
                                           const std::filesystem::path& file) {
    try {
        const std::string mode = db.execAndGet("PRAGMA journal_mode = WAL").getString();
        if (mode != "wal") {
            return std::unexpected{failure(
                OpenError::Database, std::format("can't put {} in WAL mode: its journal mode is {}",
                                                 file.string(), mode))};
        }
        db.exec("PRAGMA synchronous = FULL");
        db.exec("PRAGMA foreign_keys = ON");
    } catch (const SQLite::Exception& exception) {
        return std::unexpected{detail::sqlite_failure(file, "set up", exception)};
    }
    return {};
}

} // namespace

struct Database::State {
    /// A writer's lock, held as long as the database is open (requirement 7).
    /// Declared first, so that it's released after the connection closes.
    std::optional<ipc::LockFile> lock;
    std::unique_ptr<SQLite::Database> connection;
    bool read_only = true;
    int schema_version = 0;
    BackupOutcome backup = BackupOutcome::None;
    std::optional<std::filesystem::path> backup_path;
    std::optional<std::string> warning;
};

namespace {

/// Whether `path` exists, without following a symbolic link at its end. An
/// error other than its not existing is a failure with `error`.
std::expected<bool, OpenFailure> there(const std::filesystem::path& path, OpenError error) {
    std::error_code code;
    const std::filesystem::file_status status = std::filesystem::symlink_status(path, code);
    if (status.type() == std::filesystem::file_type::not_found) {
        return false;
    }
    if (code) {
        return std::unexpected{
            failure(error, std::format("can't look at {}: {}", path.string(), code.message()))};
    }
    return true;
}

/// A reader's library that doesn't exist yet: no connection (requirement 9).
Database empty_library() {
    return Database{std::make_unique<Database::State>()};
}

/// Opens `file` read-only, checks its identity and version (requirements 10
/// and 11), and sets the reader's settings. Returns the connection and the
/// file's version.
std::expected<std::pair<std::unique_ptr<SQLite::Database>, int>, OpenFailure>
open_read_only(const std::filesystem::path& file, int known) {
    std::unique_ptr<SQLite::Database> connection;
    try {
        connection = std::make_unique<SQLite::Database>(file.string(), SQLite::OPEN_READONLY);
        connection->setBusyTimeout(kBusyTimeoutMs);
    } catch (const SQLite::Exception& exception) {
        return std::unexpected{detail::sqlite_failure(file, "open", exception)};
    }
    const auto version = detail::probe_identity(*connection, file, known);
    if (!version) {
        return std::unexpected{version.error()};
    }
    if (*version == known) {
        try {
            connection->exec("PRAGMA foreign_keys = ON");
        } catch (const SQLite::Exception& exception) {
            return std::unexpected{detail::sqlite_failure(file, "set up", exception)};
        }
    }
    return std::pair{std::move(connection), *version};
}

Database read_only_database(std::unique_ptr<SQLite::Database> connection, int version,
                            BackupOutcome backup = BackupOutcome::None,
                            std::optional<std::filesystem::path> backup_path = {},
                            std::optional<std::string> warning = {}) {
    auto state = std::make_unique<Database::State>();
    state->connection = std::move(connection);
    state->read_only = true;
    state->schema_version = version;
    state->backup = backup;
    state->backup_path = std::move(backup_path);
    state->warning = std::move(warning);
    return Database{std::move(state)};
}

} // namespace

std::span<const Migration> migrations() noexcept {
    return kMigrations;
}

Database::Database(std::unique_ptr<State> state) noexcept : state_{std::move(state)} {}
Database::Database(Database&&) noexcept = default;
Database& Database::operator=(Database&&) noexcept = default;
Database::~Database() = default;

SQLite::Database* Database::connection() noexcept {
    return state_->connection.get();
}

const SQLite::Database* Database::connection() const noexcept {
    return state_->connection.get();
}

bool Database::read_only() const noexcept {
    return state_->read_only;
}

int Database::schema_version() const noexcept {
    return state_->schema_version;
}

BackupOutcome Database::backup() const noexcept {
    return state_->backup;
}

const std::optional<std::filesystem::path>& Database::backup_path() const noexcept {
    return state_->backup_path;
}

const std::optional<std::string>& Database::warning() const noexcept {
    return state_->warning;
}

std::expected<Database, OpenFailure> open_writer(const std::filesystem::path& folder, bool named,
                                                 std::chrono::system_clock::time_point now,
                                                 std::span<const Migration> list) {
    if (!well_formed(list)) {
        return std::unexpected{
            failure(OpenError::Database, "the migrations aren't numbered 1 to n, in order")};
    }

    // Steps 1 and 2: the folder and the lock.
    auto lock = open_folder_and_lock(folder, named);
    if (!lock) {
        return std::unexpected{std::move(lock.error())};
    }

    // Step 3: library.db, created if it doesn't exist. Nothing is written yet:
    // creating the connection doesn't touch the file's contents.
    const std::filesystem::path file = folder / kDatabaseName;
    std::unique_ptr<SQLite::Database> connection;
    try {
        connection = std::make_unique<SQLite::Database>(file.string(), SQLite::OPEN_READWRITE |
                                                                           SQLite::OPEN_CREATE);
        // Writes nothing; set now so that a migration's BEGIN IMMEDIATE
        // waits for a reader rather than failing.
        connection->setBusyTimeout(kBusyTimeoutMs);
    } catch (const SQLite::Exception& exception) {
        return std::unexpected{detail::sqlite_failure(file, "open", exception)};
    }

    // Step 4: identity and version, before anything is written, so that a
    // refused file is left byte for byte as it was, with no -wal.
    const int known = list.back().version;
    const auto version = detail::probe_identity(*connection, file, known);
    if (!version) {
        return std::unexpected{version.error()};
    }

    // Step 5: a backup, if one is due (requirements 15 to 18). Before a
    // migration, a failed backup stops it.
    const bool migrating = *version < known;
    detail::BackupStep backup = detail::back_up_if_due(
        *connection, folder, *version, migrating, std::chrono::floor<std::chrono::seconds>(now));
    std::optional<std::string> warning;
    if (backup.outcome == BackupOutcome::Failed) {
        const std::string problem = backup.problem.value_or("unknown error");
        if (migrating) {
            return std::unexpected{failure(
                OpenError::Backup,
                std::format("can't back up {} before migrating it from version {} to {}: {}",
                            file.string(), *version, known, problem))};
        }
        warning = std::format("can't back up {}: {}", file.string(), problem);
    }

    // Step 6: migrations. A new database (version 0, no tables) gets them
    // all, starting with migration 1.
    if (const auto migrated = migrate(*connection, file, *version, list); !migrated) {
        return std::unexpected{migrated.error()};
    }

    // Step 7: the connection's settings.
    if (const auto configured = configure(*connection, file); !configured) {
        return std::unexpected{configured.error()};
    }

    auto state = std::make_unique<Database::State>();
    state->lock.emplace(std::move(*lock));
    state->connection = std::move(connection);
    state->read_only = false;
    state->schema_version = known;
    state->backup = backup.outcome;
    state->backup_path = std::move(backup.path);
    state->warning = std::move(warning);
    return Database{std::move(state)};
}

std::expected<Database, OpenFailure> open_reader(const std::filesystem::path& folder, bool named,
                                                 std::chrono::system_clock::time_point now,
                                                 std::span<const Migration> list) {
    if (!well_formed(list)) {
        return std::unexpected{
            failure(OpenError::Database, "the migrations aren't numbered 1 to n, in order")};
    }
    if (folder.empty()) {
        return std::unexpected{failure(OpenError::Folder, "no library folder")};
    }

    // No folder, or no library.db in it: an empty library. Create nothing.
    auto folder_there = there(folder, OpenError::Folder);
    if (!folder_there) {
        return std::unexpected{std::move(folder_there.error())};
    }
    if (!*folder_there) {
        return empty_library();
    }
    if (const auto checked = ipc::check_state_directory(folder, named); !checked) {
        return std::unexpected{failure(
            OpenError::Folder, std::format("library folder {}: {}", folder.string(),
                                           ipc::describe(checked.error(), "--library-dir")))};
    }
    const std::filesystem::path file = folder / kDatabaseName;
    auto file_there = there(file, OpenError::Database);
    if (!file_there) {
        return std::unexpected{std::move(file_there.error())};
    }
    if (!*file_there) {
        return empty_library();
    }

    const int known = list.back().version;
    auto opened = open_read_only(file, known);
    if (!opened) {
        return std::unexpected{std::move(opened.error())};
    }
    if (opened->second == known) {
        return read_only_database(std::move(opened->first), known);
    }

    // An older version: close it, migrate it through the writer's lock, close
    // the writer, and open it read-only again.
    opened->first.reset();
    BackupOutcome backup = BackupOutcome::None;
    std::optional<std::filesystem::path> backup_path;
    std::optional<std::string> warning;
    {
        auto writer = open_writer(folder, named, now, list);
        if (!writer) {
            if (writer.error().error != OpenError::Locked) {
                return std::unexpected{std::move(writer.error())};
            }
            const std::optional<pid_t> holder = writer.error().holder;
            OpenFailure upgrade = failure(
                OpenError::NeedsUpgrade,
                holder ? std::format("the library in {} needs upgrading, and process {} holds "
                                     "its lock: try again when it has finished",
                                     folder.string(), *holder)
                       : std::format("the library in {} needs upgrading, and another process "
                                     "holds its lock: try again when it has finished",
                                     folder.string()));
            upgrade.holder = holder;
            return std::unexpected{std::move(upgrade)};
        }
        backup = writer->backup();
        backup_path = writer->backup_path();
        warning = writer->warning();
    }

    auto reopened = open_read_only(file, known);
    if (!reopened) {
        return std::unexpected{std::move(reopened.error())};
    }
    if (reopened->second != known) {
        // Someone changed it between the writer closing and this open.
        return std::unexpected{
            failure(OpenError::Database,
                    std::format("{} is at schema version {} after migrating it to version {}",
                                file.string(), reopened->second, known))};
    }
    return read_only_database(std::move(reopened->first), known, backup, std::move(backup_path),
                              std::move(warning));
}

} // namespace ks::library
