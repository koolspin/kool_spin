// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// The analyzers' versions (specs/analysis-job/spec.md requirement 11; ADR
/// 0004 §8). Each is stored with its result. Any change to what an analyzer
/// gives for the same samples, including a new qm-dsp or libebur128, must
/// raise its version; "Analysis: golden results" fails until it does.

#include <cstdint>

namespace ks::analysis {

/// The grid, and the beats at its tempo. Version 2 chooses one tempo from the
/// whole track, and fits the grid to its onsets (specs/bpm-tuning/spec.md);
/// version 1 fitted it to the beats.
inline constexpr std::uint32_t kBeatsVersion = 2;
/// Integrated loudness, loudness range, and true peak.
inline constexpr std::uint32_t kLoudnessVersion = 1;
/// The 3-band waveform summary.
inline constexpr std::uint32_t kWaveformVersion = 1;

} // namespace ks::analysis
