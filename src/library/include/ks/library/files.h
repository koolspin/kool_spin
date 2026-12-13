// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// The files and tracks in the library (specs/scanner/spec.md requirements 2,
/// 3, and 28), as they're stored, for tests and later commands.

#include <ks/ipc/messages.h>
#include <ks/library/database.h>

#include <array>
#include <chrono>
#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <vector>

namespace ks::library {

/// A row of `tracks`: one audio hash (requirement 2).
struct Track {
    std::int64_t id = 0;
    /// `hash_high` then `hash_low`, each big-endian.
    std::array<std::uint8_t, 16> hash{};
    std::uint32_t hash_version = 0;
    std::string codec;
    std::uint32_t sample_rate = 0;
    std::uint32_t channels = 0;
    std::uint64_t frames = 0;

    friend bool operator==(const Track&, const Track&) = default;
};

/// A row of `files`: one path in a music folder (requirement 3).
struct File {
    std::int64_t id = 0;
    std::int64_t folder_id = 0;
    /// The music folder's stored path.
    std::string folder;
    /// Relative to the music folder, with `/` between its components.
    std::string path;
    std::int64_t size = 0;
    std::int64_t mtime_ns = 0;
    std::int64_t ctime_ns = 0;
    std::chrono::sys_seconds added_at;
    std::optional<std::chrono::sys_seconds> missing_since;
    /// A file that was read has a track, and one that was refused has the
    /// refusal's text: never both, and never neither.
    std::optional<std::int64_t> track_id;
    std::optional<std::string> refused;
    /// Indexed by ipc::TagField.
    std::array<std::string, ipc::kTagFieldCount> tags;

    friend bool operator==(const File&, const File&) = default;
};

/// Every file, sorted by its music folder's path, then by its path, by
/// bytes; and every track, sorted by `id`.
struct Listing {
    std::vector<File> files;
    std::vector<Track> tracks;
};

/// Lists the library: empty for an empty library that a reader found.
/// Otherwise SQLite's error, in one line.
[[nodiscard]] std::expected<Listing, std::string> list_files(const Database& database);

} // namespace ks::library
