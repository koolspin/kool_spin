// SPDX-License-Identifier: GPL-3.0-or-later
// Music folders (specs/library-core/spec.md requirements 20 to 22).

#include <ks/library/folders.h>

#include <ks/library/database.h>

#include "lookup.h"
#include <SQLiteCpp/Database.h>
#include <SQLiteCpp/Exception.h>
#include <SQLiteCpp/Statement.h>
#include <sqlite3.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <expected>
#include <filesystem>
#include <format>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace ks::library {

namespace {

namespace fs = std::filesystem;

/// Whether `text` has a byte at `at`, and it's in [lo, hi].
bool in_range(std::string_view text, std::size_t at, unsigned lo, unsigned hi) {
    if (at >= text.size()) {
        return false;
    }
    const auto byte = static_cast<unsigned char>(text[at]);
    return byte >= lo && byte <= hi;
}

/// The length of the valid UTF-8 sequence that starts at `at`, or 0 if there
/// isn't one: overlong forms, surrogates, and code points above U+10FFFF are
/// invalid.
std::size_t sequence_length(std::string_view text, std::size_t at) {
    const auto lead = static_cast<unsigned char>(text[at]);
    if (lead <= 0x7FU) {
        return 1;
    }
    if (lead >= 0xC2U && lead <= 0xDFU) {
        return in_range(text, at + 1, 0x80U, 0xBFU) ? 2 : 0;
    }
    if (lead >= 0xE0U && lead <= 0xEFU) {
        const unsigned lo = lead == 0xE0U ? 0xA0U : 0x80U;
        const unsigned hi = lead == 0xEDU ? 0x9FU : 0xBFU;
        return in_range(text, at + 1, lo, hi) && in_range(text, at + 2, 0x80U, 0xBFU) ? 3 : 0;
    }
    if (lead >= 0xF0U && lead <= 0xF4U) {
        const unsigned lo = lead == 0xF0U ? 0x90U : 0x80U;
        const unsigned hi = lead == 0xF4U ? 0x8FU : 0xBFU;
        return in_range(text, at + 1, lo, hi) && in_range(text, at + 2, 0x80U, 0xBFU) &&
                       in_range(text, at + 3, 0x80U, 0xBFU)
                   ? 4
                   : 0;
    }
    return 0;
}

/// U+0000 to U+001F, or U+007F.
bool is_control(char c) {
    const auto byte = static_cast<unsigned char>(c);
    return byte <= 0x1FU || byte == 0x7FU;
}

/// Whether `name` is valid UTF-8 with no control character (requirement 20).
bool good_name(std::string_view name) {
    std::size_t at = 0;
    while (at < name.size()) {
        const std::size_t length = sequence_length(name, at);
        if (length == 0 || (length == 1 && is_control(name[at]))) {
            return false;
        }
        at += length;
    }
    return true;
}

using detail::printable;

/// Whether `inner` is `outer` or inside it, comparing whole components, so
/// that `/music2` isn't inside `/music`.
bool within(const fs::path& inner, const fs::path& outer) {
    auto in = inner.begin();
    for (auto out = outer.begin(); out != outer.end(); ++out, ++in) {
        if (in == inner.end() || *in != *out) {
            return false;
        }
    }
    return true;
}

FolderFailure failure(FolderError error, std::string message) {
    return FolderFailure{.error = error, .message = std::move(message)};
}

FolderFailure read_only(std::string_view doing) {
    return failure(FolderError::ReadOnly,
                   std::format("can't {}: the library was opened read-only", doing));
}

/// Rolls back the connection's open transaction, if it has one.
void roll_back(SQLite::Database& db) noexcept {
    if (::sqlite3_get_autocommit(db.getHandle()) != 0) {
        return;
    }
    static_cast<void>(db.tryExec("ROLLBACK"));
}

/// The writer's connection, or a failure if there's none.
std::expected<SQLite::Database*, FolderFailure> writable(Database& database,
                                                         std::string_view doing) {
    if (database.read_only()) {
        return std::unexpected{read_only(doing)};
    }
    if (database.connection() == nullptr) {
        return std::unexpected{
            failure(FolderError::Database, std::format("can't {}: no database is open", doing))};
    }
    return database.connection();
}

/// `path` lexically normal, without a trailing separator (except the root's).
std::string lexical(const fs::path& path) {
    std::string text = path.lexically_normal().string();
    while (text.size() > 1 && text.back() == '/') {
        text.pop_back();
    }
    return text;
}

} // namespace

namespace detail {

std::string printable(std::string_view text) {
    std::string out;
    std::size_t at = 0;
    while (at < text.size()) {
        const std::size_t length = sequence_length(text, at);
        if (length == 0 || (length == 1 && is_control(text[at]))) {
            out += std::format("\\x{:02X}", static_cast<unsigned char>(text[at]));
            ++at;
        } else {
            out.append(text.substr(at, length));
            at += length;
        }
    }
    return out;
}

std::vector<std::string> folder_candidates(const fs::path& path) {
    std::vector<std::string> candidates{lexical(path)};
    std::error_code code;
    const fs::path canonical = fs::canonical(path, code);
    if (!code && canonical.string() != candidates.front()) {
        candidates.push_back(canonical.string());
    }
    return candidates;
}

} // namespace detail

std::expected<Added, FolderFailure> add_music_folder(Database& database, const fs::path& path,
                                                     std::chrono::system_clock::time_point now) {
    const auto db = writable(database, "add a music folder");
    if (!db) {
        return std::unexpected{db.error()};
    }
    const std::string shown = printable(path.string());

    std::error_code code;
    const fs::path canonical = fs::canonical(path, code);
    if (code) {
        if (code == std::errc::no_such_file_or_directory || code == std::errc::not_a_directory) {
            return std::unexpected{
                failure(FolderError::NotFound, std::format("{} doesn't exist", shown))};
        }
        return std::unexpected{failure(FolderError::Database,
                                       std::format("can't resolve {}: {}", shown, code.message()))};
    }
    const bool directory = fs::is_directory(canonical, code);
    if (code) {
        return std::unexpected{failure(FolderError::Database,
                                       std::format("can't look at {}: {}", shown, code.message()))};
    }
    if (!directory) {
        return std::unexpected{
            failure(FolderError::NotADirectory, std::format("{} isn't a folder", shown))};
    }
    const std::string stored = canonical.string();
    if (!good_name(stored)) {
        return std::unexpected{
            failure(FolderError::BadName,
                    std::format("{} isn't valid UTF-8, or has a control character in its name",
                                printable(stored)))};
    }

    const std::int64_t added_at =
        std::chrono::floor<std::chrono::seconds>(now).time_since_epoch().count();
    SQLite::Database& connection = **db;
    try {
        connection.exec("BEGIN IMMEDIATE");
        SQLite::Statement existing{connection, "SELECT path FROM music_folders"};
        while (existing.executeStep()) {
            const std::string other = existing.getColumn(0).getString();
            if (other == stored) {
                connection.exec("COMMIT");
                return Added{.path = stored, .already = true};
            }
            const fs::path other_path{other};
            if (within(canonical, other_path) || within(other_path, canonical)) {
                const bool inside = within(canonical, other_path);
                roll_back(connection);
                return std::unexpected{failure(
                    FolderError::Nested,
                    std::format("can't add {}: it {} {}, a music folder already in the library",
                                printable(stored), inside ? "is inside" : "contains",
                                printable(other)))};
            }
        }
        SQLite::Statement insert{connection,
                                 "INSERT INTO music_folders (path, added_at) VALUES (?, ?)"};
        insert.bind(1, stored);
        insert.bind(2, added_at);
        insert.exec();
        connection.exec("COMMIT");
    } catch (const std::exception& error) {
        roll_back(connection);
        return std::unexpected{
            failure(FolderError::Database,
                    std::format("can't add {}: {}", printable(stored), error.what()))};
    }
    return Added{.path = stored, .already = false};
}

std::expected<std::string, FolderFailure> remove_music_folder(Database& database,
                                                              const fs::path& path) {
    const auto db = writable(database, "remove a music folder");
    if (!db) {
        return std::unexpected{db.error()};
    }
    const std::vector<std::string> candidates = detail::folder_candidates(path);

    SQLite::Database& connection = **db;
    try {
        connection.exec("BEGIN IMMEDIATE");
        for (const std::string& candidate : candidates) {
            SQLite::Statement remove{connection, "DELETE FROM music_folders WHERE path = ?"};
            remove.bind(1, candidate);
            if (remove.exec() > 0) {
                connection.exec("COMMIT");
                return candidate;
            }
        }
        roll_back(connection);
    } catch (const std::exception& error) {
        roll_back(connection);
        return std::unexpected{
            failure(FolderError::Database,
                    std::format("can't remove {}: {}", printable(path.string()), error.what()))};
    }
    return std::unexpected{
        failure(FolderError::NotFound,
                std::format("{} isn't a music folder in the library", printable(path.string())))};
}

std::expected<std::vector<MusicFolder>, FolderFailure> music_folders(const Database& database) {
    std::vector<MusicFolder> folders;
    const SQLite::Database* const db = database.connection();
    if (db == nullptr) {
        return folders;
    }
    try {
        SQLite::Statement query{
            *db, "SELECT path, added_at, scanned_at FROM music_folders ORDER BY path"};
        while (query.executeStep()) {
            MusicFolder folder{.path = query.getColumn(0).getString(),
                               .added_at = std::chrono::sys_seconds{
                                   std::chrono::seconds{query.getColumn(1).getInt64()}}};
            if (!query.getColumn(2).isNull()) {
                folder.scanned_at =
                    std::chrono::sys_seconds{std::chrono::seconds{query.getColumn(2).getInt64()}};
            }
            folders.push_back(std::move(folder));
        }
    } catch (const std::exception& error) {
        return std::unexpected{failure(
            FolderError::Database, std::format("can't list the music folders: {}", error.what()))};
    }
    return folders;
}

} // namespace ks::library
