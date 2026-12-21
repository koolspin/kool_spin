// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// The analyzers, run on one pass over a track's samples
/// (specs/analysis-job/spec.md requirements 2 to 10; ADR 0004 §8): a grid
/// fitted to the whole track's onsets (specs/bpm-tuning/spec.md requirements
/// 1 to 4) and the beats qm-dsp's tracker finds at its tempo, libebur128's
/// loudness, and a 3-band waveform summary. Nothing here includes qm-dsp or
/// libebur128, and nothing here runs on an audio thread.

#include <ks/analysis/results.h>

#include <cstdint>
#include <memory>
#include <span>

namespace ks::analysis {

/// Analyzes a track given a block of samples at a time. Movable, not
/// copyable.
///
/// It streams: it keeps no more of the audio than one analysis window, and
/// what it keeps grows only with the track's beats, detection function, and
/// waveform. finish() gives exactly the same Analysis, bit for bit, however
/// the frames were split into calls to add() (requirement 3).
class Analyzer {
public:
    /// An analyzer for a track at `rate` Hz.
    /// @pre rate is from ipc::kMinTrackRate to ipc::kMaxTrackRate
    explicit Analyzer(std::uint32_t rate);

    Analyzer(const Analyzer&) = delete;
    Analyzer& operator=(const Analyzer&) = delete;
    Analyzer(Analyzer&&) noexcept;
    Analyzer& operator=(Analyzer&&) noexcept;
    ~Analyzer();

    /// Takes the next frames: interleaved stereo, as Decoder::read() gives
    /// them, any number at a time. A sample that is NaN or infinite counts as
    /// 0 (requirement 4).
    /// @pre samples.size() is even, and finish() hasn't been called
    void add(std::span<const float> samples);

    /// Ends the track, and returns what the analysis found.
    /// @pre called once
    [[nodiscard]] Analysis finish();

private:
    struct State;
    std::unique_ptr<State> state_;
};

} // namespace ks::analysis
