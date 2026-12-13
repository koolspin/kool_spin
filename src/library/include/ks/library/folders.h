// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// Music folders: the folders the user adds to the library (ADR 0004 §5,
/// specs/library-core/spec.md requirements 13 and 20 to 22). Nothing here
/// prints anything.

#include <ks/library/database.h>

#include <chrono>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace ks::library {

/// A music folder in the library.
struct MusicFolder {
    /// Canonical, absolute, valid UTF-8, with no control characters.
    std::string path;
    /// When it was added, from the writer's clock.
    std::chrono::sys_seconds added_at;
    /// The start of the last scan that walked it whole, and read or refused
    /// every file in it that needed reading (specs/scanner/spec.md
    /// requirement 22); nothing if none has.
    std::optional<std::chrono::sys_seconds> scanned_at = std::nullopt;
};

/// Why a music-folder operation failed.
enum class FolderError : std::uint8_t {
    /// The path doesn't exist (add), or matches no music folder (remove).
    NotFound,
    /// The path isn't a directory.
    NotADirectory,
    /// Its canonical path isn't valid UTF-8, or has a control character.
    BadName,
    /// It's inside a music folder in the library, or contains one.
    Nested,
    /// The database was opened by open_reader().
    ReadOnly,
    /// An error from the file system or SQLite.
    Database,
};

struct FolderFailure {
    FolderError error = FolderError::Database;
    /// One line, without a prefix: what failed, naming the path.
    std::string message;
};

/// What adding a music folder did.
struct Added {
    /// The canonical path, as stored.
    std::string path;
    /// True if it was in the library already, and nothing changed.
    bool already = false;
};

/// Adds the folder `path`, which must be absolute, at the time `now`
/// (requirement 20). Adding one that's there already changes nothing, its
/// `added_at` included.
[[nodiscard]] std::expected<Added, FolderFailure>
add_music_folder(Database& database, const std::filesystem::path& path,
                 std::chrono::system_clock::time_point now);

/// Removes the music folder that `path`, which must be absolute, names
/// (requirement 21): its stored path, lexically; or else, if it exists, its
/// canonical path. Returns the stored path of the folder removed.
[[nodiscard]] std::expected<std::string, FolderFailure>
remove_music_folder(Database& database, const std::filesystem::path& path);

/// Every music folder, sorted by the bytes of its path (requirement 22).
/// Empty for an empty library.
[[nodiscard]] std::expected<std::vector<MusicFolder>, FolderFailure>
music_folders(const Database& database);

} // namespace ks::library
