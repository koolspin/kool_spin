// SPDX-License-Identifier: GPL-3.0-or-later
// The files and tracks in the library, as they're stored (specs/scanner/spec.md
// requirements 2 and 3).

#include <ks/library/files.h>

#include <ks/ipc/messages.h>
#include <ks/library/database.h>

#include <SQLiteCpp/Column.h>
#include <SQLiteCpp/Database.h>
#include <SQLiteCpp/Statement.h>

#include <algorithm>
#include <array>
#include <chrono>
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

std::chrono::sys_seconds seconds(const SQLite::Column& column) {
    return std::chrono::sys_seconds{std::chrono::seconds{column.getInt64()}};
}

/// The files, each joined to its music folder's path, sorted by that path and
/// then by the file's, by bytes (the default BINARY collation).
void read_files(const SQLite::Database& db, Listing& listing) {
    SQLite::Statement query{
        db, "SELECT f.id, f.folder_id, mf.path, f.path, f.size, f.mtime_ns, f.ctime_ns, "
            "f.added_at, f.missing_since, f.track_id, f.refused, f.title, f.artist, f.album, "
            "f.album_artist, f.genre, f.comment, f.composer, f.remixer, f.label, f.grouping, "
            "f.year, f.track_number, f.bpm, f.initial_key "
            "FROM files AS f JOIN music_folders AS mf ON mf.id = f.folder_id "
            "ORDER BY mf.path, f.path"};
    constexpr int kFirstTag = 11;
    while (query.executeStep()) {
        File file{.id = query.getColumn(0).getInt64(),
                  .folder_id = query.getColumn(1).getInt64(),
                  .folder = query.getColumn(2).getString(),
                  .path = query.getColumn(3).getString(),
                  .size = query.getColumn(4).getInt64(),
                  .mtime_ns = query.getColumn(5).getInt64(),
                  .ctime_ns = query.getColumn(6).getInt64(),
                  .added_at = seconds(query.getColumn(7)),
                  .missing_since = std::nullopt,
                  .track_id = std::nullopt,
                  .refused = std::nullopt,
                  .tags = {}};
        if (!query.getColumn(8).isNull()) {
            file.missing_since = seconds(query.getColumn(8));
        }
        if (!query.getColumn(9).isNull()) {
            file.track_id = query.getColumn(9).getInt64();
        }
        if (!query.getColumn(10).isNull()) {
            file.refused = query.getColumn(10).getString();
        }
        int column = kFirstTag;
        for (std::string& tag : file.tags) {
            tag = query.getColumn(column).getString();
            ++column;
        }
        listing.files.push_back(std::move(file));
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
