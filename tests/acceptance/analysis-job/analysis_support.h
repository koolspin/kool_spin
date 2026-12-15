// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Shared by specs/analysis-job/spec.md's acceptance tests: the signals they
// analyze (click tracks, sines, noise, and silence), running an Analyzer over
// them in blocks, the fixture, and an analysis segment's contents.

#include <ks/analysis/analyzer.h>
#include <ks/analysis/grid.h>
#include <ks/analysis/results.h>
#include <ks/analysis/versions.h>
#include <ks/decode/decoder.h>
#include <ks/decode/identity.h>
#include <ks/ipc/analysis_segment.h>
#include <ks/ipc/messages.h>
#include <ks/ipc/region.h>

#include "decode_support.h"
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <memory>
#include <numbers>
#include <optional>
#include <random>
#include <span>
#include <string_view>
#include <vector>

namespace ks::analysis_job::test {

/// The fixture at `name` in data/.
inline std::filesystem::path fixture(std::string_view name) {
    return std::filesystem::path{KS_ANALYSIS_TEST_DATA} / name;
}

/// The fixture's tempo and first beat (data/make.sh).
inline constexpr double kDrumsBpm = 126.0;
inline constexpr double kDrumsFirstBeatSeconds = 0.1;

/// Samples and their rate.
struct Signal {
    std::uint32_t rate = 44'100;
    /// Interleaved stereo.
    std::vector<float> samples;

    [[nodiscard]] std::uint64_t frames() const { return samples.size() / 2; }
};

/// The frame of the click `index` of a click track at `bpm`, starting at
/// `first` seconds, at `rate`.
inline std::uint64_t click_frame(double bpm, double first, std::uint32_t rate, int index) {
    return static_cast<std::uint64_t>(
        std::llround((first + (static_cast<double>(index) * 60.0 / bpm)) * rate));
}

/// `seconds` of stereo clicks at `bpm`, both channels the same, the first at
/// `first` seconds, as in tests/deps/qm_dsp_test.cpp: each a 30 ms burst of
/// decaying noise over a decaying 60 Hz thump. `count`, if given, stops after
/// that many clicks.
inline Signal click_track(double bpm, double first, double seconds, std::uint32_t rate,
                          std::optional<int> count = std::nullopt) {
    Signal signal{.rate = rate, .samples = {}};
    const auto frames = static_cast<std::size_t>(std::llround(seconds * rate));
    signal.samples.assign(frames * 2, 0.0F);
    const std::span<float> samples{signal.samples};
    const auto click = static_cast<std::size_t>(0.03 * rate);
    std::uint32_t noise = 1;
    for (int beat = 0; count.value_or(beat + 1) > beat; ++beat) {
        const std::uint64_t start = click_frame(bpm, first, rate, beat);
        if (start >= frames) {
            break;
        }
        for (std::size_t n = 0; n < click && start + n < frames; ++n) {
            noise = (noise * 1'664'525U) + 1'013'904'223U;
            const double white =
                (static_cast<double>(noise >> 8U) / static_cast<double>(1U << 24U)) - 0.5;
            const double t = static_cast<double>(n) / rate;
            const double decay = std::exp(-t / 0.008);
            const auto value = static_cast<float>(
                decay * ((0.6 * white) + (0.4 * std::sin(2.0 * std::numbers::pi * 60.0 * t))));
            const std::size_t frame = static_cast<std::size_t>(start) + n;
            samples[frame * 2] = value;
            samples[(frame * 2) + 1] = value;
        }
    }
    return signal;
}

/// The frames of every click in a click track made by click_track().
inline std::vector<std::uint64_t> click_frames(double bpm, double first, double seconds,
                                               std::uint32_t rate) {
    const auto frames = static_cast<std::uint64_t>(std::llround(seconds * rate));
    std::vector<std::uint64_t> clicks;
    for (int beat = 0;; ++beat) {
        const std::uint64_t frame = click_frame(bpm, first, rate, beat);
        if (frame >= frames) {
            return clicks;
        }
        clicks.push_back(frame);
    }
}

/// `seconds` of a stereo sine at `frequency` and `amplitude` (linear), both
/// channels the same.
inline Signal sine(double frequency, double amplitude, double seconds, std::uint32_t rate) {
    Signal signal{.rate = rate, .samples = {}};
    const auto frames = static_cast<std::size_t>(std::llround(seconds * rate));
    signal.samples.reserve(frames * 2);
    for (std::size_t n = 0; n < frames; ++n) {
        const double phase =
            2.0 * std::numbers::pi * frequency * static_cast<double>(n) / static_cast<double>(rate);
        const auto value = static_cast<float>(amplitude * std::sin(phase));
        signal.samples.push_back(value);
        signal.samples.push_back(value);
    }
    return signal;
}

/// `frames` of stereo silence.
inline Signal silence(std::uint64_t frames, std::uint32_t rate = 44'100) {
    return Signal{.rate = rate,
                  .samples = std::vector<float>(static_cast<std::size_t>(frames) * 2)};
}

/// `seconds` of full-scale white noise, from -1 to 1, the two channels
/// different.
inline Signal noise(double seconds, std::uint32_t rate = 44'100) {
    std::mt19937 generator{7};
    std::uniform_real_distribution<float> uniform{-1.0F, 1.0F};
    Signal signal{.rate = rate, .samples = {}};
    const auto frames = static_cast<std::size_t>(std::llround(seconds * rate));
    signal.samples.reserve(frames * 2);
    for (std::size_t n = 0; n < frames * 2; ++n) {
        signal.samples.push_back(uniform(generator));
    }
    return signal;
}

/// Linear amplitude of `dbfs`.
inline double amplitude_of(double dbfs) {
    return std::pow(10.0, dbfs / 20.0);
}

/// What an Analyzer finds in `signal`, given `block` frames to each add()
/// (all of them at once for 0).
inline analysis::Analysis analyze(const Signal& signal, std::size_t block = 0) {
    analysis::Analyzer analyzer{signal.rate};
    const std::span<const float> samples{signal.samples};
    if (block == 0) {
        analyzer.add(samples);
    } else {
        for (std::size_t start = 0; start < samples.size(); start += block * 2) {
            analyzer.add(samples.subspan(start, std::min(block * 2, samples.size() - start)));
        }
    }
    return analyzer.finish();
}

/// What an Analyzer finds in `signal`, given blocks of random sizes, from 0
/// to 10,000 frames, from `seed`.
inline analysis::Analysis analyze_randomly(const Signal& signal, std::uint32_t seed) {
    analysis::Analyzer analyzer{signal.rate};
    std::mt19937 generator{seed};
    std::uniform_int_distribution<std::size_t> size{0, 10'000};
    const std::span<const float> samples{signal.samples};
    std::size_t start = 0;
    while (start < samples.size()) {
        const std::size_t count = std::min(size(generator) * 2, samples.size() - start);
        analyzer.add(samples.subspan(start, count));
        start += count;
    }
    return analyzer.finish();
}

/// The samples of the audio file at `path`, decoded as the worker decodes it.
inline Signal decoded(const std::filesystem::path& path) {
    decode::Decoder decoder = decode::test::open_decoder(path);
    const std::uint32_t rate = decoder.info().sample_rate;
    return Signal{.rate = rate, .samples = decode::test::decode_all(decoder)};
}

/// Writes `signal` to `path` as a 32-bit float stereo WAV.
inline void write_wav(const std::filesystem::path& path, const Signal& signal) {
    decode::test::write_wav_f32(path, signal.rate, 2, signal.samples);
}

/// The message a worker sends for `found`, the analysis of a track at `rate`
/// whose audio hash is `identity`'s.
inline ipc::msg::Analysis summary_of(const analysis::Analysis& found, std::uint32_t rate,
                                     const decode::AudioIdentity& identity) {
    ipc::msg::Analysis summary{.hash_low = identity.hash.low,
                               .hash_high = identity.hash.high,
                               .hash_version = decode::kAudioHashVersion,
                               .beats_version = analysis::kBeatsVersion,
                               .loudness_version = analysis::kLoudnessVersion,
                               .waveform_version = analysis::kWaveformVersion,
                               .sample_rate = rate,
                               .frames = found.frames,
                               .has_grid = found.grid.has_value(),
                               .bpm = found.grid ? found.grid->bpm : 0.0,
                               .first_beat = found.grid ? found.grid->first_beat : 0.0,
                               .beats = found.beats.size(),
                               .has_integrated = found.loudness.integrated.has_value(),
                               .integrated = found.loudness.integrated.value_or(0.0),
                               .range = found.loudness.range,
                               .has_true_peak = found.loudness.true_peak.has_value(),
                               .true_peak = found.loudness.true_peak.value_or(0.0),
                               .frames_per_point = found.waveform.frames_per_point,
                               .points = found.waveform.points.size()};
    return summary;
}

/// The first `count` beats in the analysis segment `region`.
inline std::vector<std::uint64_t> beats_in(const ipc::Region& region, std::uint64_t count) {
    const std::span<const std::byte> bytes = region.bytes();
    REQUIRE(count <= ipc::kMaxAnalysisBeats);
    REQUIRE(bytes.size() >= ipc::kAnalysisSegmentSize);
    std::vector<std::uint64_t> beats(static_cast<std::size_t>(count));
    // memcpy() takes no null pointer, even for no bytes.
    if (beats.empty()) {
        return beats;
    }
    std::memcpy(beats.data(), bytes.subspan(ipc::kAnalysisBeatsOffset).data(),
                beats.size() * sizeof(std::uint64_t));
    return beats;
}

/// The first `count` waveform points in the analysis segment `region`.
inline std::vector<ipc::WaveformPoint> points_in(const ipc::Region& region, std::uint64_t count) {
    const std::span<const std::byte> bytes = region.bytes();
    REQUIRE(count <= ipc::kMaxWaveformPoints);
    REQUIRE(bytes.size() >= ipc::kAnalysisSegmentSize);
    std::vector<ipc::WaveformPoint> points(static_cast<std::size_t>(count));
    if (points.empty()) {
        return points;
    }
    std::memcpy(points.data(), bytes.subspan(ipc::kAnalysisWaveformOffset).data(),
                points.size() * sizeof(ipc::WaveformPoint));
    return points;
}

/// Writes `beats` and `points` into the analysis segment `region`, as a
/// worker would.
inline void write_segment(const ipc::Region& region, std::span<const std::uint64_t> beats,
                          std::span<const ipc::WaveformPoint> points) {
    const std::span<std::byte> bytes = region.bytes();
    REQUIRE(bytes.size() >= ipc::kAnalysisSegmentSize);
    REQUIRE(beats.size() <= ipc::kMaxAnalysisBeats);
    REQUIRE(points.size() <= ipc::kMaxWaveformPoints);
    // memcpy() takes no null pointer, even for no bytes.
    if (!beats.empty()) {
        std::memcpy(bytes.subspan(ipc::kAnalysisBeatsOffset).data(), beats.data(),
                    beats.size_bytes());
    }
    if (!points.empty()) {
        std::memcpy(bytes.subspan(ipc::kAnalysisWaveformOffset).data(), points.data(),
                    points.size_bytes());
    }
}

/// A new analysis segment, mapped read-write.
inline std::unique_ptr<decode::test::Segment> make_analysis_segment() {
    return decode::test::make_segment(ipc::SegmentKind::Analysis, ipc::kAnalysisLayoutVersion,
                                      ipc::kAnalysisSegmentSize);
}

} // namespace ks::analysis_job::test
