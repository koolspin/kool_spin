// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// The results file and the baselines (specs/bpm-evaluation/spec.md
// requirements 14 to 16): writing it, reading it back, and comparing a run
// with a baseline.

#include <ks/analysis/grid.h>

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ks::bpm_evaluation {

/// The results file's first line.
inline constexpr std::string_view kResultsHeader = "kool_spin bpm-evaluation 1";

/// What one track scored.
struct TrackResult {
    std::string name;
    /// The annotated (or true) tempo.
    double annotated = 0.0;
    /// The grid's BPM as found; none without a grid.
    std::optional<double> found;
    /// The tempo scored: found, folded into the run's range.
    std::optional<double> scored;
    bool accuracy1 = false;
    bool accuracy2 = false;
    /// The grid score: on the synthetic set only.
    std::optional<bool> grid;

    friend bool operator==(const TrackResult&, const TrackResult&) = default;
};

/// A score as a percentage in hundredths of a point: 3691 is 36.91%.
using Hundredths = std::int64_t;

/// A run's results, or a baseline's.
struct Results {
    /// "synthetic" or "giantsteps".
    std::string set;
    std::uint32_t beats_version = 0;
    analysis::BpmRange range;
    /// Every scored track, in name order.
    std::vector<TrackResult> tracks;
    Hundredths accuracy1 = 0;
    Hundredths accuracy2 = 0;
    /// On the synthetic set only.
    std::optional<Hundredths> grid;

    friend bool operator==(const Results&, const Results&) = default;
};

/// The percentage of `tracks` that `count` is, rounded to hundredths of a
/// point; 0 with no tracks.
[[nodiscard]] Hundredths percentage(std::size_t count, std::size_t tracks);

/// Sorts `tracks` by name, and fills in the scores from them.
[[nodiscard]] Results tally(std::string set, std::uint32_t beats_version, analysis::BpmRange range,
                            std::vector<TrackResult> tracks);

/// `value` as a percentage with two decimals, such as "36.91".
[[nodiscard]] std::string format_hundredths(Hundredths value);

/// The results file's text (requirement 14).
[[nodiscard]] std::string format_results(const Results& results);

/// Reads a results file's text, or says which line is wrong and why
/// (requirement 16): "line <n>: <problem>".
[[nodiscard]] std::expected<Results, std::string> parse_results(std::string_view text);

/// A run compared with a baseline (requirement 15).
struct Comparison {
    /// Why they can't be compared, if they can't: another set, range, or
    /// tracks.
    std::optional<std::string> incomparable;
    /// The lines to print: each score's change, then each track that changed.
    std::vector<std::string> lines;
    /// One line for each score that dropped by more than 1.00 point.
    std::vector<std::string> regressions;
    /// True if any score rose.
    bool improved = false;
    /// Set when the baseline is for another beats version.
    std::optional<std::string> note;
};

/// Compares `run` with `baseline`.
[[nodiscard]] Comparison compare(const Results& baseline, const Results& run);

} // namespace ks::bpm_evaluation
