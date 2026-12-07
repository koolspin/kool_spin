// SPDX-License-Identifier: GPL-3.0-or-later
// Opening the library database (specs/library-core/spec.md requirements 5 to
// 19). open_reader() is still a stub: it fails.

#include <ks/library/database.h>

#include <ks/ipc/runtime_dir.h>
#include <ks/ipc/state_dir.h>
#include <ks/library/paths.h>

#include "open.h"
#include <SQLiteCpp/Database.h>
#include <SQLiteCpp/Exception.h>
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
};

OpenFailure not_built() {
    return OpenFailure{
        .error = OpenError::Database, .message = "not built yet", .holder = {}, .version = {}};
}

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
                                                 std::chrono::system_clock::time_point /*now*/,
                                                 std::span<const Migration> list) {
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
    } catch (const SQLite::Exception& exception) {
        return std::unexpected{detail::sqlite_failure(file, "open", exception)};
    }

    // Step 4: identity and version, before anything is written, so that a
    // refused file is left byte for byte as it was, with no -wal.
    const int known = list.empty() ? 0 : list.back().version;
    const auto version = detail::probe_identity(*connection, file, known);
    if (!version) {
        return std::unexpected{version.error()};
    }

    // Step 5, the backup if one is due, goes here (plan task 8).
    // Steps 6 and 7, migrations and the connection's settings: plan task 4.

    auto state = std::make_unique<Database::State>();
    state->lock.emplace(std::move(*lock));
    state->connection = std::move(connection);
    state->read_only = false;
    state->schema_version = *version;
    return Database{std::move(state)};
}

std::expected<Database, OpenFailure> open_reader(const std::filesystem::path& /*folder*/,
                                                 bool /*named*/,
                                                 std::chrono::system_clock::time_point /*now*/,
                                                 std::span<const Migration> /*list*/) {
    return std::unexpected{not_built()};
}

} // namespace ks::library
