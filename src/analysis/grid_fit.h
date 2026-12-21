// SPDX-License-Identifier: GPL-3.0-or-later
//
// The constant grid fitted to a whole track's onsets
// (specs/bpm-tuning/spec.md requirements 3 and 5). Private to ks::analysis.
#pragma once

#include <ks/analysis/grid.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace ks::analysis {

/// The grid whose lines collect the most of `onsets` (from onsets(), in
/// tempo.h), of the periods within 1.5% of `period`, in steps, and all their
/// phases. A line collects the onset around it, weighted by a Gaussian.
/// `step` is the frames in a step, and `frames` the track's length.
///
/// None if there are no onsets, or if the grid's BPM is outside 10 to 1,000,
/// or its first beat after the track's end. What it gives is always finite.
/// It takes memory linear in the track's length, and so is its time past
/// about 10 minutes.
std::optional<Grid> fit_grid(std::span<const double> onsets, double period, double steps_per_second,
                             std::size_t step, std::uint64_t frames);

} // namespace ks::analysis
