// SPDX-License-Identifier: GPL-3.0-or-later
// The files and tracks in the library, as they're stored (specs/scanner/spec.md
// requirements 2 and 3).

#include <ks/library/files.h>

#include <ks/ipc/messages.h>
#include <ks/library/database.h>

#include "rows.h"
#include <SQLiteCpp/Column.h>
#include <SQLiteCpp/Database.h>
#include <SQLiteCpp/Statement.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <expected>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <utility>

namespace ks::library {

namespace {

/// The files, each joined to its music folder's path, sorted by that path and
/// then by the file's, by bytes (the default BINARY collation).
void read_files(const SQLite::Database& db, Listing& listing) {
    detail::Statement query{
        db, std::format("SELECT {} FROM files AS f JOIN music_folders AS mf ON mf.id = f.folder_id "
                        "ORDER BY mf.path, f.path",
                        detail::kFileColumns)};
    while (query.step()) {
        listing.files.push_back(detail::read_file(query));
    }
}

/// The tracks, sorted by `id`.
void read_tracks(const SQLite::Database& db, Listing& listing) {
    SQLite::Statement query{db, "SELECT id, hash, hash_version, codec, sample_rate, channels, "
                                "frames FROM tracks ORDER BY id"};
    while (query.executeStep()) {
        Track track{.id = query.getColumn(0).getInt64(),
                    .hash = {},
                    .hash_version = static_cast<std::uint32_t>(query.getColumn(2).getInt64()),
                    .codec = query.getColumn(3).getString(),
                    .sample_rate = static_cast<std::uint32_t>(query.getColumn(4).getInt64()),
                    .channels = static_cast<std::uint32_t>(query.getColumn(5).getInt64()),
                    .frames = static_cast<std::uint64_t>(query.getColumn(6).getInt64())};
        const SQLite::Column hash = query.getColumn(1);
        const auto size = static_cast<std::size_t>(hash.getBytes());
        // The schema's CHECK makes it 16 bytes; copy no more than fits.
        const std::span bytes{static_cast<const std::uint8_t*>(hash.getBlob()),
                              std::min(size, track.hash.size())};
        std::ranges::copy(bytes, track.hash.begin());
        listing.tracks.push_back(std::move(track));
    }
}

} // namespace

std::expected<Listing, std::string> list_files(const Database& database) {
    Listing listing;
    const SQLite::Database* const db = database.connection();
    if (db == nullptr) {
        return listing;
    }
    try {
        read_files(*db, listing);
        read_tracks(*db, listing);
    } catch (const std::exception& error) {
        return std::unexpected{std::format("can't list the files: {}", error.what())};
    }
    return listing;
}

} // namespace ks::library
