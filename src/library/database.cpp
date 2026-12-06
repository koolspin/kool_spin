// SPDX-License-Identifier: GPL-3.0-or-later
// Stubs until the build loop implements specs/library-core/spec.md: every
// open fails.

#include <ks/library/database.h>

#include <array>
#include <chrono>
#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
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

} // namespace

struct Database::State {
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

std::expected<Database, OpenFailure> open_writer(const std::filesystem::path& /*folder*/,
                                                 bool /*named*/,
                                                 std::chrono::system_clock::time_point /*now*/,
                                                 std::span<const Migration> /*list*/) {
    return std::unexpected{not_built()};
}

std::expected<Database, OpenFailure> open_reader(const std::filesystem::path& /*folder*/,
                                                 bool /*named*/,
                                                 std::chrono::system_clock::time_point /*now*/,
                                                 std::span<const Migration> /*list*/) {
    return std::unexpected{not_built()};
}

} // namespace ks::library
