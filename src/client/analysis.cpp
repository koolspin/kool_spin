// SPDX-License-Identifier: GPL-3.0-or-later
#include <ks/client/analysis.h>

#include <ks/analysis/grid.h>
#include <ks/analysis/results.h>
#include <ks/ipc/analysis_segment.h>
#include <ks/ipc/messages.h>
#include <ks/ipc/region.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace ks::client {

std::expected<analysis::Analysis, std::string> read_analysis(int segment,
                                                             const ipc::msg::Analysis& summary) {
    using Failure = std::unexpected<std::string>;
    // The counts come from a message that decode() checked; they must still
    // fit the segment before anything is read from it.
    if (summary.beats > ipc::kMaxAnalysisBeats || summary.points > ipc::kMaxWaveformPoints) {
        return Failure{"more beats or points than a segment holds"};
    }
    std::expected<ipc::Region, ipc::MapFailure> region = ipc::Region::map(
        segment, ipc::SegmentKind::Analysis, ipc::kAnalysisLayoutVersion, ipc::Access::ReadOnly);
    if (!region) {
        return Failure{"the segment isn't an analysis segment"};
    }
    // The size is our own mapping's, never a header's.
    const std::span<const std::byte> bytes = region->bytes();
    if (bytes.size() < ipc::kAnalysisSegmentSize) {
        return Failure{"the segment is too small"};
    }

    // Copied out, each value read once, and only then checked: the worker
    // that wrote them isn't trusted.
    analysis::Analysis result;
    result.frames = summary.frames;
    result.beats.resize(static_cast<std::size_t>(summary.beats));
    if (!result.beats.empty()) {
        std::memcpy(result.beats.data(), bytes.subspan(ipc::kAnalysisBeatsOffset).data(),
                    result.beats.size() * sizeof(std::uint64_t));
    }
    result.waveform.frames_per_point = summary.frames_per_point;
    result.waveform.points.resize(static_cast<std::size_t>(summary.points));
    if (!result.waveform.points.empty()) {
        std::memcpy(result.waveform.points.data(),
                    bytes.subspan(ipc::kAnalysisWaveformOffset).data(),
                    result.waveform.points.size() * sizeof(ipc::WaveformPoint));
    }

    std::optional<std::uint64_t> last;
    std::size_t index = 0;
    for (const std::uint64_t beat : result.beats) {
        if (beat >= summary.frames) {
            return Failure{std::format("beat {} is at frame {}, past the end", index + 1, beat)};
        }
        if (last && beat <= *last) {
            return Failure{std::format("beat {} isn't after the one before it", index + 1)};
        }
        last = beat;
        ++index;
    }

    if (summary.has_grid) {
        result.grid = analysis::Grid{.bpm = summary.bpm, .first_beat = summary.first_beat};
    }
    if (summary.has_integrated) {
        result.loudness.integrated = summary.integrated;
    }
    result.loudness.range = summary.range;
    if (summary.has_true_peak) {
        result.loudness.true_peak = summary.true_peak;
    }
    return result;
}

} // namespace ks::client
