// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// The analysis-job fuzz targets' checks (specs/analysis-job/spec.md
// requirements 30 and 31). They live in a header, with no test framework, so
// that the fuzz targets can include it, and "Analysis: the fuzz targets'
// checks" compiles, lints, and runs them in every preset.

#include <ks/analysis/analyzer.h>
#include <ks/analysis/results.h>
#include <ks/analysis/versions.h>
#include <ks/client/analysis.h>
#include <ks/ipc/analysis_segment.h>
#include <ks/ipc/fd.h>
#include <ks/ipc/messages.h>
#include <ks/ipc/region.h>
#include <ks/ipc/segment.h>
#include <ks/ipc/track_segment.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <system_error>
#include <vector>

namespace ks::analysis_job::test {

/// Reads the input a little-endian integer at a time; past its end, 0.
class InputReader {
public:
    explicit InputReader(std::span<const std::byte> input) noexcept : rest_{input} {}

    template <typename T>
    T next() noexcept {
        std::array<std::byte, sizeof(T)> bytes{};
        const std::size_t count = std::min(bytes.size(), rest_.size());
        std::ranges::copy(rest_.first(count), bytes.begin());
        rest_ = rest_.subspan(count);
        T value{};
        std::memcpy(&value, bytes.data(), sizeof value);
        return value;
    }

    [[nodiscard]] std::span<const std::byte> rest() const noexcept { return rest_; }

private:
    std::span<const std::byte> rest_;
};

/// True if `found` is what an analysis of `frames` frames at `rate` may be:
/// its summary encodes, and so would decode, and its beats and points are
/// what read_analysis() accepts.
inline bool valid_analysis(const analysis::Analysis& found, std::uint32_t rate,
                           std::uint64_t frames) {
    const std::uint32_t per_point = ipc::waveform_frames_per_point(rate);
    if (found.frames != frames || found.waveform.frames_per_point != per_point ||
        found.waveform.points.size() != ipc::waveform_points(frames, per_point) ||
        found.beats.size() > ipc::kMaxAnalysisBeats) {
        return false;
    }
    std::optional<std::uint64_t> last;
    for (const std::uint64_t beat : found.beats) {
        if (beat >= frames || (last && beat <= *last)) {
            return false;
        }
        last = beat;
    }
    const ipc::msg::Analysis summary{.hash_low = 0,
                                     .hash_high = 0,
                                     .hash_version = 1,
                                     .beats_version = analysis::kBeatsVersion,
                                     .loudness_version = analysis::kLoudnessVersion,
                                     .waveform_version = analysis::kWaveformVersion,
                                     .sample_rate = rate,
                                     .frames = frames,
                                     .has_grid = found.grid.has_value(),
                                     .bpm = found.grid ? found.grid->bpm : 0.0,
                                     .first_beat = found.grid ? found.grid->first_beat : 0.0,
                                     .beats = found.beats.size(),
                                     .has_integrated = found.loudness.integrated.has_value(),
                                     .integrated = found.loudness.integrated.value_or(0.0),
                                     .range = found.loudness.range,
                                     .has_true_peak = found.loudness.true_peak.has_value(),
                                     .true_peak = found.loudness.true_peak.value_or(0.0),
                                     .frames_per_point = per_point,
                                     .points = found.waveform.points.size()};
    return ipc::encode(ipc::Message{.request_id = 1, .body = ipc::msg::Analyzed{summary}})
        .has_value();
}

/// The rates ks_analyzer_fuzz chooses from.
inline constexpr std::array<std::uint32_t, 6> kFuzzRates{8'000,  22'050, 44'100,
                                                         48'000, 96'000, ipc::kMaxTrackRate};

/// ks_analyzer_fuzz's checks: the input's first byte chooses a rate, its
/// next four, eight block sizes of 1 to 16 frames, cycled; the rest is
/// samples, as float bits, NaN and infinities included. The analysis must be
/// valid_analysis().
inline bool analyzer_checks_hold(std::span<const std::byte> input) {
    InputReader reader{input};
    const auto choice = reader.next<std::uint8_t>();
    const std::uint32_t rate = std::span{kFuzzRates}[choice % kFuzzRates.size()];
    const auto sizes = reader.next<std::uint32_t>();
    const std::span<const std::byte> rest = reader.rest();
    std::vector<float> samples((rest.size() / sizeof(float)) & ~std::size_t{1});
    if (!samples.empty()) {
        std::memcpy(samples.data(), rest.data(), samples.size() * sizeof(float));
    }

    analysis::Analyzer analyzer{rate};
    const std::span<const float> all{samples};
    std::size_t start = 0;
    unsigned which = 0;
    while (start < all.size()) {
        // From 1 to 16 frames: a block of none would never end the loop.
        const std::size_t frames = ((sizes >> ((which % 8U) * 4U)) & 0xFU) + 1;
        const std::size_t count = std::min(frames * 2, all.size() - start);
        analyzer.add(all.subspan(start, count));
        start += count;
        ++which;
    }
    return valid_analysis(analyzer.finish(), rate, samples.size() / 2);
}

/// One analysis segment, made once, and reused for every input.
class FuzzSegment {
public:
    /// The segment, or nothing if it couldn't be made.
    static const FuzzSegment* get() {
        static const std::unique_ptr<FuzzSegment> kSegment = make();
        return kSegment.get();
    }

    [[nodiscard]] int fd() const noexcept { return fd_.get(); }
    [[nodiscard]] std::span<std::byte> bytes() const noexcept { return region_.bytes(); }

private:
    FuzzSegment(ipc::Fd fd, ipc::Region region) noexcept
        : fd_{std::move(fd)}, region_{std::move(region)} {}

    static std::unique_ptr<FuzzSegment> make() {
        std::error_code error;
        const std::filesystem::path dir = std::filesystem::temp_directory_path(error);
        if (error) {
            return nullptr;
        }
        std::expected<ipc::SegmentFactory, std::error_code> factory =
            ipc::SegmentFactory::open(dir);
        if (!factory) {
            return nullptr;
        }
        std::expected<ipc::Fd, std::error_code> fd = factory->create(
            ipc::SegmentKind::Analysis, ipc::kAnalysisLayoutVersion, ipc::kAnalysisSegmentSize);
        if (!fd) {
            return nullptr;
        }
        std::expected<ipc::Region, ipc::MapFailure> region =
            ipc::Region::map(fd->get(), ipc::SegmentKind::Analysis, ipc::kAnalysisLayoutVersion,
                             ipc::Access::ReadWrite);
        if (!region) {
            return nullptr;
        }
        return std::unique_ptr<FuzzSegment>{new FuzzSegment{std::move(*fd), std::move(*region)}};
    }

    ipc::Fd fd_;
    ipc::Region region_;
};

/// ks_analysis_segment_fuzz's checks: the input gives a summary's frames and
/// beats, as small numbers, and then the bytes of the beats; the waveform's
/// bytes can be any values. read_analysis() must never crash, and
/// what it accepts must hold beats that increase strictly, each below the
/// frames, as many as the summary says, and as many points.
inline bool segment_checks_hold(std::span<const std::byte> input) {
    const FuzzSegment* const segment = FuzzSegment::get();
    if (segment == nullptr) {
        return false;
    }
    InputReader reader{input};
    const std::uint64_t frames = reader.next<std::uint32_t>() % 100'000U;
    const std::uint64_t beats =
        std::min<std::uint64_t>(reader.next<std::uint16_t>() % 1'024U, frames);
    const std::span<const std::byte> rest = reader.rest();

    // The beats' bytes, then the waveform's, from the input.
    const std::span<std::byte> bytes = segment->bytes();
    const std::size_t beat_bytes = static_cast<std::size_t>(beats) * sizeof(std::uint64_t);
    std::ranges::fill(bytes.subspan(ipc::kAnalysisBeatsOffset, beat_bytes), std::byte{0});
    std::ranges::copy(rest.first(std::min(beat_bytes, rest.size())),
                      bytes.subspan(ipc::kAnalysisBeatsOffset).begin());

    const ipc::msg::Analysis summary{.hash_low = 0,
                                     .hash_high = 0,
                                     .hash_version = 1,
                                     .beats_version = 1,
                                     .loudness_version = 1,
                                     .waveform_version = 1,
                                     .sample_rate = 44'100,
                                     .frames = frames,
                                     .has_grid = false,
                                     .bpm = 0.0,
                                     .first_beat = 0.0,
                                     .beats = beats,
                                     .has_integrated = false,
                                     .integrated = 0.0,
                                     .range = 0.0,
                                     .has_true_peak = false,
                                     .true_peak = 0.0,
                                     .frames_per_point = 441,
                                     .points = ipc::waveform_points(frames, 441)};
    const std::expected<analysis::Analysis, std::string> read =
        client::read_analysis(segment->fd(), summary);
    if (!read) {
        return !read.error().empty();
    }
    std::optional<std::uint64_t> last;
    for (const std::uint64_t beat : read->beats) {
        if (beat >= frames || (last && beat <= *last)) {
            return false;
        }
        last = beat;
    }
    return read->beats.size() == beats && read->waveform.points.size() == summary.points &&
           read->frames == frames;
}

} // namespace ks::analysis_job::test
