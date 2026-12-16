// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// The tracks' analyses, as they're stored (specs/analysis-storage/spec.md
/// requirements 1, 2, and 27), for tests and later commands.

#include <ks/library/database.h>

#include <chrono>
#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <vector>

namespace ks::library {

/// A row of `analyses`: a track's result, or its refusal (requirement 2).
struct StoredAnalysis {
    std::int64_t track_id = 0;
    std::uint32_t beats_version = 0;
    std::uint32_t loudness_version = 0;
    std::uint32_t waveform_version = 0;
    std::chrono::sys_seconds analyzed_at;
    /// A refusal's text; nothing for a result.
    std::optional<std::string> refused;
    /// A result's values; each is nothing for a refusal. `bpm` and
    /// `first_beat` are the grid as found, and are both nothing without a
    /// grid; `integrated` and `true_peak` are nothing when there are none.
    std::optional<std::uint32_t> sample_rate;
    std::optional<std::uint64_t> frames;
    std::optional<double> bpm;
    std::optional<double> first_beat;
    std::optional<std::uint64_t> beats;
    std::optional<double> integrated;
    std::optional<double> loudness_range;
    std::optional<double> true_peak;
    std::optional<std::uint64_t> points;

    friend bool operator==(const StoredAnalysis&, const StoredAnalysis&) = default;
};

/// Every analysis, sorted by `track_id`: empty for an empty library that a
/// reader found. Otherwise
/// SQLite's error, in one line.
[[nodiscard]] std::expected<std::vector<StoredAnalysis>, std::string>
list_analyses(const Database& database);

} // namespace ks::library
