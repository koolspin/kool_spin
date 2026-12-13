// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// Private to ks::library: a scan's second phase, reading the files that need
/// it and storing the answers in batches (specs/scanner/spec.md requirements
/// 2, 3, 15, 16, 18, and 23).

#include <ks/library/scan.h>

#include <SQLiteCpp/Database.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>

namespace ks::library::detail {

/// A music file that needs reading (requirement 11).
struct ReadRequest {
    /// Its music folder's index in the scan's report, and its row.
    std::size_t folder = 0;
    std::int64_t folder_id = 0;
    /// Relative to its music folder, and in full.
    std::string path;
    std::string full_path;
    /// Its file's row, if it has one.
    std::optional<std::int64_t> row;
};

/// What became of a file that needed reading.
enum class ReadOutcome : std::uint8_t {
    /// Read, with no row at its path: a row was added.
    Added,
    /// Read, with a row at its path: the row was updated.
    Changed,
    /// Read, with no row at its path: a missing file of its track took the
    /// path (requirement 17).
    Moved,
    /// Refused: its row was added or updated, and flagged.
    Refused,
    /// Unavailable: nothing was written.
    Unavailable,
};

/// Where the reading's results go.
struct ReadSink {
    /// Each line of requirement 26, without the `ks-library: ` prefix.
    std::function<void(std::string)> say;
    /// What became of the request at this index, once it's known.
    std::function<void(std::size_t, ReadOutcome)> done;
    /// For a request that ends Moved, the id of the row that moved, called
    /// just before done(). May be empty.
    std::function<void(std::size_t, std::int64_t)> moved;
};

/// The 16 bytes stored for a hash (requirement 2): `high`, then `low`, each
/// big-endian.
[[nodiscard]] std::array<std::uint8_t, 16> hash_bytes(std::uint64_t high,
                                                      std::uint64_t low) noexcept;

/// Reads `requests`, in order, through the reader that `connect` gives (it's
/// called only if there's a request), and writes the answers in batches. A
/// file read at a path with no row takes the row of a missing file of its
/// track, if there's one that no request names (requirement 17).
/// `start` is the scan's start, in seconds since the Unix epoch. Throws
/// SQLite::Exception if the database fails; what was committed stays.
void read_files(SQLite::Database& db, const ScanOptions& options, std::int64_t start,
                std::span<const ReadRequest> requests, const Connect& connect,
                const ReadSink& sink);

} // namespace ks::library::detail
