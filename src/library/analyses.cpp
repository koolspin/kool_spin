// SPDX-License-Identifier: GPL-3.0-or-later
// Listing the analyses (specs/analysis-storage/spec.md requirement 27).

#include <ks/library/analyses.h>

#include <ks/library/database.h>

#include <SQLiteCpp/Column.h>
#include <SQLiteCpp/Database.h>
#include <SQLiteCpp/Statement.h>

#include <chrono>
#include <cstdint>
#include <exception>
#include <expected>
#include <format>
#include <optional>
#include <string>
#include <vector>

namespace ks::library {

namespace {

std::optional<std::string> optional_text(const SQLite::Column& column) {
    if (column.isNull()) {
        return std::nullopt;
    }
    return column.getString();
}

template <typename Int>
std::optional<Int> optional_integer(const SQLite::Column& column) {
    if (column.isNull()) {
        return std::nullopt;
    }
    return static_cast<Int>(column.getInt64());
}

std::optional<double> optional_real(const SQLite::Column& column) {
    if (column.isNull()) {
        return std::nullopt;
    }
    return column.getDouble();
}

} // namespace

std::expected<std::vector<StoredAnalysis>, std::string> list_analyses(const Database& database) {
    std::vector<StoredAnalysis> analyses;
    const SQLite::Database* const db = database.connection();
    if (db == nullptr) {
        return analyses;
    }
    try {
        SQLite::Statement query{
            *db, "SELECT track_id, beats_version, loudness_version, waveform_version, "
                 "analyzed_at, refused, sample_rate, frames, bpm, first_beat, beats, integrated, "
                 "loudness_range, true_peak, points FROM analyses ORDER BY track_id"};
        while (query.executeStep()) {
            analyses.push_back(StoredAnalysis{
                .track_id = query.getColumn(0).getInt64(),
                .beats_version = static_cast<std::uint32_t>(query.getColumn(1).getInt64()),
                .loudness_version = static_cast<std::uint32_t>(query.getColumn(2).getInt64()),
                .waveform_version = static_cast<std::uint32_t>(query.getColumn(3).getInt64()),
                .analyzed_at =
                    std::chrono::sys_seconds{std::chrono::seconds{query.getColumn(4).getInt64()}},
                .refused = optional_text(query.getColumn(5)),
                .sample_rate = optional_integer<std::uint32_t>(query.getColumn(6)),
                .frames = optional_integer<std::uint64_t>(query.getColumn(7)),
                .bpm = optional_real(query.getColumn(8)),
                .first_beat = optional_real(query.getColumn(9)),
                .beats = optional_integer<std::uint64_t>(query.getColumn(10)),
                .integrated = optional_real(query.getColumn(11)),
                .loudness_range = optional_real(query.getColumn(12)),
                .true_peak = optional_real(query.getColumn(13)),
                .points = optional_integer<std::uint64_t>(query.getColumn(14)),
            });
        }
    } catch (const std::exception& error) {
        return std::unexpected{std::format("can't list the analyses: {}", error.what())};
    }
    return analyses;
}

} // namespace ks::library
