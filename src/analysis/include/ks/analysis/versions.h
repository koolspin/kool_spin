// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// The analyzers' versions (specs/analysis-job/spec.md requirement 11; ADR
/// 0004 §8). Each is stored with its result. Any change to what an analyzer
/// gives for the same samples, including a new qm-dsp or libebur128, must
/// raise its version; "Analysis: golden results" fails until it does.

#include <cstdint>

namespace ks::analysis {

/// The beats, and the grid fitted to them.
inline constexpr std::uint32_t kBeatsVersion = 1;
/// Integrated loudness, loudness range, and true peak.
inline constexpr std::uint32_t kLoudnessVersion = 1;
/// The 3-band waveform summary.
inline constexpr std::uint32_t kWaveformVersion = 1;

} // namespace ks::analysis
