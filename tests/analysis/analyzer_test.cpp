// SPDX-License-Identifier: GPL-3.0-or-later
//
// The analyzer's grid and beats together (specs/bpm-tuning/spec.md
// requirements 3 to 5), on tracks long enough to have beats, which the
// analyzer's fuzz target never makes.

#include <ks/analysis/analyzer.h>

#include <ks/analysis/results.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <numbers>
#include <random>
#include <vector>

namespace {

using Catch::Matchers::WithinAbs;
using Catch::Matchers::WithinRel;
using ks::analysis::Analysis;

constexpr std::uint32_t kRate = 44'100;

/// Interleaved stereo with a click, 10 ms of a decaying 1 kHz tone, every
/// `period` frames from `first` on.
std::vector<float> clicks(double seconds, double first, double period) {
    const auto frames = static_cast<std::size_t>(seconds * kRate);
    constexpr std::size_t kClickFrames = kRate / 100;
    std::vector<float> samples(frames * 2, 0.0F);
    for (int beat = 0; first + (beat * period) < static_cast<double>(frames); ++beat) {
        const auto start = static_cast<std::size_t>(std::lround(first + (beat * period)));
        for (std::size_t i = 0; i < kClickFrames && start + i < frames; ++i) {
            const double t = static_cast<double>(i) / kRate;
            const auto value = static_cast<float>(0.8 * std::exp(-t * 400.0) *
                                                  std::sin(2.0 * std::numbers::pi * 1'000.0 * t));
            samples[2 * (start + i)] = value;
            samples[(2 * (start + i)) + 1] = value;
        }
    }
    return samples;
}

Analysis analyze(const std::vector<float>& samples) {
    ks::analysis::Analyzer analyzer{kRate};
    analyzer.add(samples);
    return analyzer.finish();
}

/// Checks everything about the grid and the beats that holds for any track.
void check_in_range(const Analysis& found) {
    CHECK(std::ranges::adjacent_find(found.beats, std::greater_equal{}) == found.beats.end());
    CHECK((found.beats.empty() || found.beats.back() < found.frames));
    CHECK(found.grid.has_value() == (found.beats.size() >= 4));
    if (found.grid) {
        // The tempos tried, and the 1.5% around them the grid is fitted in.
        CHECK(found.grid->bpm >= 60.0 * 0.98);
        CHECK(found.grid->bpm <= 200.0 * 1.02);
        CHECK(found.grid->first_beat >= 0.0);
        CHECK(found.grid->first_beat <= static_cast<double>(found.frames));
    }
}

} // namespace

TEST_CASE("Analyzer: the beats keep to the grid's tempo") {
    const double bpm = GENERATE(98.0, 126.0, 140.3, 174.0);
    CAPTURE(bpm);
    const double period = 60.0 * kRate / bpm;
    const Analysis found = analyze(clicks(60.0, 5'000.0, period));
    check_in_range(found);
    REQUIRE(found.grid.has_value());
    if (!found.grid) {
        return;
    }
    CHECK_THAT(found.grid->bpm, WithinRel(bpm, 0.0005));
    REQUIRE(found.beats.size() > 50);
    // Each beat is on a step of 512 frames, so the first and the last are
    // each up to a step or so from their lines.
    const auto intervals = static_cast<double>(found.beats.size() - 1);
    const double spacing =
        static_cast<double>(found.beats.back() - found.beats.front()) / intervals;
    CHECK_THAT(spacing, WithinAbs(60.0 * kRate / found.grid->bpm, 4.0 * 512.0 / intervals));
}

TEST_CASE("Analyzer: full-scale noise gives nothing out of range") {
    // Not std::uniform_real_distribution, which differs between libraries.
    std::mt19937 random{7};
    std::vector<float> samples(std::size_t{30} * kRate * 2);
    std::ranges::generate(samples, [&] { return random() % 2 == 0 ? 1.0F : -1.0F; });
    check_in_range(analyze(samples));
}

TEST_CASE("Analyzer: samples near the largest float give nothing out of range") {
    std::vector<float> samples = clicks(30.0, 0.0, 21'000.0);
    std::ranges::transform(samples, samples.begin(),
                           [](float sample) { return sample * std::numeric_limits<float>::max(); });
    REQUIRE(std::ranges::all_of(samples, [](float sample) { return std::isfinite(sample); }));
    check_in_range(analyze(samples));
}

TEST_CASE("Analyzer: one click in a minute of silence has no grid") {
    const Analysis found = analyze(clicks(60.0, 30.0 * kRate, 60.0 * kRate));
    check_in_range(found);
    // Beats are kept only around the click.
    CHECK(found.beats.size() < 4);
    CHECK(!found.grid.has_value());
}
