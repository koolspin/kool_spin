// SPDX-License-Identifier: GPL-3.0-or-later
// Acceptance tests for specs/bpm-tuning/spec.md that need no set of tracks:
// the beats of a tempo that changes (requirement 4), the analyzer's version
// (requirement 7), and the evaluation's range (requirement 13).

#include <ks/analysis/analyzer.h>
#include <ks/analysis/grid.h>
#include <ks/analysis/versions.h>

#include "evaluate.h"
#include "scoring.h"
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <span>
#include <string_view>
#include <vector>

namespace {

using ks::analysis::BpmRange;

constexpr std::uint32_t kRate = 44'100;
constexpr double kSeconds = 120.0;
/// How far a beat may be from a click: 20 ms.
constexpr double kTolerance = 0.02 * kRate;

/// Clicks whose tempo changes: `bpm(seconds)` is the tempo at a time.
struct Changing {
    std::string_view name;
    double (*bpm)(double seconds);
};

/// The frames of the clicks, from 0.3 s to just before the end, in order.
std::vector<double> click_frames(const Changing& track) {
    std::vector<double> frames;
    double seconds = 0.3;
    while (seconds < kSeconds - 0.5) {
        frames.push_back(std::floor(seconds * kRate));
        seconds += 60.0 / track.bpm(seconds);
    }
    return frames;
}

/// Two minutes of silence with a click at each of `clicks`, both channels the
/// same: 30 ms of a decaying 1 kHz sine.
std::vector<float> render(std::span<const double> clicks) {
    std::vector<float> made(static_cast<std::size_t>(kSeconds * kRate) * 2);
    const std::span<float> samples{made};
    constexpr auto kClick = static_cast<std::size_t>(0.03 * kRate);
    for (const double click : clicks) {
        const auto start = static_cast<std::size_t>(click);
        for (std::size_t n = 0; n < kClick; ++n) {
            const double t = static_cast<double>(n) / kRate;
            const auto value = static_cast<float>(
                0.8 * std::sin(2.0 * std::numbers::pi * 1'000.0 * t) * std::exp(-t / 0.006));
            samples[(start + n) * 2] = value;
            samples[((start + n) * 2) + 1] = value;
        }
    }
    return made;
}

/// The share of `points` within the tolerance of one of `targets`, which are
/// in order.
double share_near(std::span<const double> points, std::span<const double> targets) {
    if (points.empty()) {
        return 0.0;
    }
    const auto near = std::ranges::count_if(points, [&](double point) {
        const auto next = std::ranges::lower_bound(targets, point - kTolerance);
        return next != targets.end() && *next <= point + kTolerance;
    });
    return static_cast<double>(near) / static_cast<double>(points.size());
}

} // namespace

TEST_CASE("BPM tuning: beats follow a changing tempo", "[bpm-tuning]") {
    constexpr std::array<Changing, 4> kTracks{
        Changing{.name = "a drift from 120 to 126 BPM",
                 .bpm = [](double t) { return 120.0 + (6.0 * t / kSeconds); }},
        Changing{.name = "a drift from 110 to 130 BPM",
                 .bpm = [](double t) { return 110.0 + (20.0 * t / kSeconds); }},
        Changing{.name = "a wander of 2% either way every 30 s",
                 .bpm =
                     [](double t) {
                         return 122.0 *
                                (1.0 + (0.02 * std::sin(2.0 * std::numbers::pi * t / 30.0)));
                     }},
        Changing{.name = "a step from 120 to 128 BPM",
                 .bpm = [](double t) { return t < 60.0 ? 120.0 : 128.0; }},
    };
    for (const Changing& track : kTracks) {
        CAPTURE(track.name);
        const std::vector<double> clicks = click_frames(track);
        ks::analysis::Analyzer analyzer{kRate};
        analyzer.add(render(clicks));
        const ks::analysis::Analysis found = analyzer.finish();
        const std::vector<double> beats{found.beats.begin(), found.beats.end()};
        const double on_clicks = share_near(beats, clicks);
        const double with_beats = share_near(clicks, beats);
        CAPTURE(clicks.size(), beats.size(), on_clicks, with_beats);
        CHECK(on_clicks >= 0.95);
        CHECK(with_beats >= 0.95);
    }
}

TEST_CASE("BPM tuning: the version", "[bpm-tuning]") {
    // Raised with the analyzer's output, so that `ks-library analyze` analyzes
    // every track again.
    CHECK(ks::analysis::kBeatsVersion == 2);
}

TEST_CASE("BPM tuning: the evaluation's range", "[bpm-tuning]") {
    // It stays when the app's default changes, so that the scores keep their
    // meaning and the baselines can be compared.
    constexpr BpmRange kExpected{.low = 60.0, .high = 175.0};
    CHECK(ks::bpm_evaluation::kEvaluationRange == kExpected);
    CHECK(ks::analysis::kDefaultBpmRange == BpmRange{.low = 65.0, .high = 140.0});
    constexpr std::array<std::string_view, 1> kArgs{"synthetic"};
    const auto options = ks::bpm_evaluation::parse_options(kArgs);
    REQUIRE(options.has_value());
    CHECK(options->range == kExpected);
}
