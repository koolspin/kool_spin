// SPDX-License-Identifier: GPL-3.0-or-later
//
// A track's tempo, chosen from the whole of its detection function
// (specs/bpm-tuning/spec.md requirements 1, 2, and 5). Private to
// ks::analysis.
//
// Every function takes one value for each step of the detection function, and
// `steps_per_second`, the sample rate over the step. No input makes any of
// them give a value that isn't finite, and each takes memory and time linear
// in the track's length.
#pragma once

#include <optional>
#include <span>
#include <vector>

namespace ks::analysis {

/// The onset function: `detection` less its mean over the 0.4 s around each
/// value, with what falls below 0 set to 0. As long as `detection`.
std::vector<double> onsets(std::span<const double> detection, double steps_per_second);

/// The autocorrelation of `onsets` less their mean, over the whole track, in
/// steps from lag 0, which is 1, to the longest lag choose_tempo() reads, or
/// to the track's end if that's sooner. Empty if there's nothing to
/// correlate: no onsets, or all of them equal.
std::vector<double> autocorrelation(std::span<const double> onsets, double steps_per_second);

/// The beat's period, in steps and not a whole number of them, of the tempo
/// from 60 to 200 BPM that scores best on `autocorrelation`, or none if no
/// tempo scores above 0.
std::optional<double> choose_tempo(std::span<const double> autocorrelation,
                                   double steps_per_second);

} // namespace ks::analysis
