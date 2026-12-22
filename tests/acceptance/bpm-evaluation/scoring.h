// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// The scores of specs/bpm-evaluation/spec.md (requirements 6 to 8):
// Accuracy1, Accuracy2, and the synthetic set's grid score. Protected, so
// that tuning the analyzer can't change what it's measured by.

#include <ks/analysis/grid.h>

#include <cstdint>
#include <optional>
#include <span>

namespace ks::bpm_evaluation {

/// The range the scores are taken at unless --range says otherwise, and the
/// baselines are recorded at. It isn't the app's default range, 65 to 140
/// (<ks/analysis/grid.h>): that shows a track above about 145 BPM at half its
/// tempo, so it could never be right by Accuracy1
/// (specs/bpm-tuning/spec.md requirement 13).
inline constexpr analysis::BpmRange kEvaluationRange{.low = 60.0, .high = 175.0};

/// How far a tempo may be from the annotated one: 4%.
inline constexpr double kTempoTolerance = 0.04;
/// How far a grid's tempo may be from the true one for the grid score: 0.1%.
inline constexpr double kGridTempoTolerance = 0.001;
/// How far a true beat may be from a line of the grid: 10 ms.
inline constexpr double kGridBeatToleranceSeconds = 0.010;

/// The tempo scored: the grid's BPM as found, folded into `range`; none
/// without a grid (requirement 6).
/// @pre range.valid()
[[nodiscard]] std::optional<double> scored_tempo(const std::optional<analysis::Grid>& grid,
                                                 analysis::BpmRange range);

/// True if `tempo` is within 4% of `annotated` (Accuracy1).
[[nodiscard]] bool accuracy1(std::optional<double> tempo, double annotated);

/// True if `tempo` is within 4% of `annotated`, or of 2, 3, 1/2, or 1/3 times
/// it (Accuracy2).
[[nodiscard]] bool accuracy2(std::optional<double> tempo, double annotated);

/// The synthetic set's grid score (requirement 8), apart from Accuracy1,
/// which the caller checks: `grid`'s BPM as found, doubled or halved if that
/// brings it within 0.1% of `true_bpm`, must be within 0.1% of it, and each
/// of `beats` (frames at `rate`) must lie within 10 ms of one of the lines
/// that BPM gives from the grid's first beat.
[[nodiscard]] bool grid_on_beats(const std::optional<analysis::Grid>& grid, double true_bpm,
                                 std::span<const double> beats, std::uint32_t rate);

} // namespace ks::bpm_evaluation
