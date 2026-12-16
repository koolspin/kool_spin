// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// What an analysis finds (specs/analysis-job/spec.md requirement 8).

#include <ks/analysis/grid.h>
#include <ks/ipc/analysis_segment.h>

#include <cstdint>
#include <optional>
#include <vector>

namespace ks::analysis {

/// A track's loudness, from libebur128 (requirement 9).
struct Loudness {
    /// Integrated loudness in LUFS; none for silence, or a track shorter than
    /// the measurement's gate.
    std::optional<double> integrated;
    /// Loudness range in LU; 0 when it can't be measured.
    double range = 0.0;
    /// The higher of the two channels' true peaks, in dBTP; none for silence.
    std::optional<double> true_peak;

    friend bool operator==(const Loudness&, const Loudness&) = default;
};

/// A track's 3-band waveform summary (requirement 10).
struct Waveform {
    /// ipc::waveform_frames_per_point() of the track's rate.
    std::uint32_t frames_per_point = 0;
    /// ipc::waveform_points() of the track's frames: the last may cover fewer
    /// frames than the others.
    std::vector<ipc::WaveformPoint> points;

    friend bool operator==(const Waveform&, const Waveform&) = default;
};

/// Everything an analysis finds.
struct Analysis {
    /// The grid as found, not folded; none with fewer than 4 beats.
    std::optional<Grid> grid;
    /// The beats, in frames, strictly increasing, each below `frames`.
    std::vector<std::uint64_t> beats;
    Loudness loudness;
    Waveform waveform;
    /// How many frames were analyzed.
    std::uint64_t frames = 0;

    friend bool operator==(const Analysis&, const Analysis&) = default;
};

} // namespace ks::analysis
