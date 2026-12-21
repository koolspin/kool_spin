// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// A constant beat grid, and folding it into a BPM range
/// (specs/analysis-job/spec.md requirements 6 and 7; ADR 0004 §8).

namespace ks::analysis {

/// A constant beat grid: a tempo, and where its first beat is.
struct Grid {
    /// Beats per minute.
    double bpm = 0.0;
    /// The first beat at or after frame 0, in frames of the track's audio, at
    /// its rate: a fraction of a frame is kept.
    double first_beat = 0.0;

    friend bool operator==(const Grid&, const Grid&) = default;
};

/// The tempos a grid is folded into: `low` to `high`, both included.
struct BpmRange {
    double low = 0.0;
    double high = 0.0;

    /// True if `low` is above 0, and `high` is finite and at least twice
    /// `low`, so that every tempo has a fold inside the range.
    [[nodiscard]] bool valid() const noexcept;

    friend bool operator==(const BpmRange&, const BpmRange&) = default;
};

/// The range a grid is folded into until the user sets their own
/// (requirement 7): the maintainer's choice, so that hip-hop isn't shown at
/// twice its tempo (specs/bpm-tuning/spec.md requirement 13).
inline constexpr BpmRange kDefaultBpmRange{.low = 65.0, .high = 140.0};

/// `grid` with its BPM doubled while it's below `range.low`, and halved while
/// it's above `range.high`. A BPM in the range isn't changed, and the first
/// beat never is.
/// @pre range.valid(), and grid.bpm is finite and above 0
[[nodiscard]] Grid fold(Grid grid, BpmRange range) noexcept;

} // namespace ks::analysis
