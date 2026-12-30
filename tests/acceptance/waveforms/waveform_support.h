// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Helpers for the waveforms acceptance tests (specs/waveforms/spec.md), without
// Qt: decks, analyses, and where a row's grid lines are.

#include <ks/analysis/grid.h>
#include <ks/analysis/results.h>
#include <ks/client/snapshot.h>
#include <ks/ipc/analysis_segment.h>
#include <ks/ui_model/waveform.h>

#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

namespace ks::waveforms::test {

using ipc::WaveformPoint;

/// The host clock's time `seconds` after the tests' start.
inline std::chrono::steady_clock::time_point at(double seconds) {
    using Clock = std::chrono::steady_clock;
    return Clock::time_point{std::chrono::hours{1}} +
           std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>{seconds});
}

/// A deck that plays, at `position`, in track frames, a wholly decoded track.
inline client::DeckInfo playing_deck(double position, double rate = 1.0,
                                     std::uint64_t sample_rate = 44'100,
                                     std::uint64_t frames = 26'460'000) {
    return client::DeckInfo{.loaded = true,
                            .playing = true,
                            .waiting = false,
                            .complete = true,
                            .track_id = 1,
                            .track_sample_rate = sample_rate,
                            .track_frames = frames,
                            .frames_ready = frames,
                            .position = position,
                            .rate = rate,
                            .cue = 0.0,
                            .host_time = at(0.0),
                            .output_latency = {}};
}

/// An analysis of `frames` frames at `sample_rate`, with every point `point`,
/// and a grid if `bpm` isn't 0.
inline analysis::Analysis make_analysis(std::uint64_t frames, std::uint32_t sample_rate,
                                        double bpm = 0.0, double first_beat = 0.0,
                                        WaveformPoint point = {}) {
    analysis::Analysis found;
    found.frames = frames;
    if (bpm != 0.0) {
        found.grid = analysis::Grid{.bpm = bpm, .first_beat = first_beat};
    }
    found.waveform.frames_per_point = ipc::waveform_frames_per_point(sample_rate);
    found.waveform.points.assign(
        static_cast<std::size_t>(ipc::waveform_points(frames, found.waveform.frames_per_point)),
        point);
    return found;
}

/// Where the grid lines of `view`, in a row `width` pixels wide, are drawn.
inline std::vector<double> grid_lines(const ui_model::RowView& view, double width) {
    std::vector<double> lines;
    if (!(view.line_spacing > 0.0)) {
        return lines;
    }
    for (int n = 0; n < 10'000; ++n) {
        const double x = view.first_line + (n * view.line_spacing);
        if (!(x < width)) {
            break;
        }
        if (x >= view.start && x <= view.end) {
            lines.push_back(x);
        }
    }
    return lines;
}

} // namespace ks::waveforms::test
