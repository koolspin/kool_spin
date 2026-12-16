// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// The analysis segment's layout (ADR 0004 §2; specs/analysis-job/spec.md
/// requirements 12 and 13): an analysis job's beats and waveform, which can
/// be larger than a message. The supervisor creates one for each analysis
/// job; the worker writes it, and the client reads it once the worker has
/// gone. How many beats and points it holds is in the job's message, never in
/// the segment.

#include <ks/ipc/region.h>
#include <ks/ipc/track_segment.h>

#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace ks::ipc {

/// The layout version in an analysis segment's header.
inline constexpr std::uint32_t kAnalysisLayoutVersion = 1;

/// The most beats an analysis segment holds.
inline constexpr std::uint64_t kMaxAnalysisBeats = std::uint64_t{1} << 22U;
/// The most waveform points an analysis segment holds.
inline constexpr std::uint64_t kMaxWaveformPoints = std::uint64_t{1} << 22U;

/// About how many waveform points a second of audio has (requirement 10).
inline constexpr std::uint32_t kWaveformPointsPerSecond = 100;

/// A waveform point: each band's peak over the point's frames, times 255,
/// rounded (requirement 10). The segment holds them in this order, low, mid,
/// high, one byte each.
struct WaveformPoint {
    std::uint8_t low = 0;
    std::uint8_t mid = 0;
    std::uint8_t high = 0;

    friend bool operator==(const WaveformPoint&, const WaveformPoint&) = default;
};
static_assert(sizeof(WaveformPoint) == 3 && std::is_trivially_copyable_v<WaveformPoint>);

/// Where the beats start: an array of kMaxAnalysisBeats 64-bit frame numbers.
inline constexpr std::size_t kAnalysisBeatsOffset = kSegmentHeaderSize;
/// Where the waveform starts: an array of kMaxWaveformPoints WaveformPoints.
inline constexpr std::size_t kAnalysisWaveformOffset =
    kAnalysisBeatsOffset + (static_cast<std::size_t>(kMaxAnalysisBeats) * sizeof(std::uint64_t));
/// Every analysis segment's size, in bytes, before rounding up to a page.
inline constexpr std::size_t kAnalysisSegmentSize =
    kAnalysisWaveformOffset +
    (static_cast<std::size_t>(kMaxWaveformPoints) * sizeof(WaveformPoint));

/// The frames in a waveform point at `rate`: rate / 100, rounded down, and at
/// least 1 (requirement 10).
[[nodiscard]] constexpr std::uint32_t waveform_frames_per_point(std::uint32_t rate) noexcept {
    const std::uint32_t frames = rate / kWaveformPointsPerSecond;
    return frames == 0 ? 1 : frames;
}

/// The waveform points in a track of `frames` frames at `frames_per_point`:
/// the last may be shorter than the others.
/// @pre frames_per_point > 0
[[nodiscard]] constexpr std::uint64_t waveform_points(std::uint64_t frames,
                                                      std::uint32_t frames_per_point) noexcept {
    return (frames / frames_per_point) + (frames % frames_per_point == 0 ? 0 : 1);
}

// A track of kMaxTrackFrames at kMinTrackRate fits (requirement 12).
static_assert(waveform_points(kMaxTrackFrames, waveform_frames_per_point(kMinTrackRate)) <=
              kMaxWaveformPoints);

} // namespace ks::ipc
