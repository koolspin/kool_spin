// SPDX-License-Identifier: GPL-3.0-or-later
// specs/bpm-evaluation/spec.md, criteria "Scoring": Accuracy1, Accuracy2, and
// the grid score.

#include "scoring.h"

#include <ks/analysis/grid.h>

#include <catch2/catch_test_macros.hpp>

#include <optional>
#include <vector>

namespace ks::bpm_evaluation {
namespace {

TEST_CASE("BPM: Accuracy1 and Accuracy2", "[bpm-evaluation]") {
    for (const double tempo : {100.0, 96.0, 104.0}) {
        CAPTURE(tempo);
        CHECK(accuracy1(tempo, 100.0));
        CHECK(accuracy2(tempo, 100.0));
    }
    for (const double tempo : {95.9, 104.1, 150.0, 66.7}) {
        CAPTURE(tempo);
        CHECK(!accuracy1(tempo, 100.0));
        CHECK(!accuracy2(tempo, 100.0));
    }
    for (const double tempo : {200.0, 300.0, 50.0, 33.4}) {
        CAPTURE(tempo);
        CHECK(!accuracy1(tempo, 100.0));
        CHECK(accuracy2(tempo, 100.0));
    }
    CHECK(!accuracy1(std::nullopt, 100.0));
    CHECK(!accuracy2(std::nullopt, 100.0));

    // The tempo scored is the grid's, folded into the range.
    const std::optional<double> scored =
        scored_tempo(analysis::Grid{.bpm = 240.0, .first_beat = 0.0}, analysis::kDefaultBpmRange);
    CHECK(scored == std::optional{120.0});
    CHECK(accuracy1(scored, 120.0));
    CHECK(!scored_tempo(std::nullopt, analysis::kDefaultBpmRange).has_value());
}

TEST_CASE("BPM: the grid score", "[bpm-evaluation]") {
    constexpr std::uint32_t kRate = 44'100;
    constexpr double kFirst = 1'000.0;
    // Two minutes of beats at 120 BPM: one every 22,050 frames.
    std::vector<double> beats;
    beats.reserve(240);
    for (int n = 0; n < 240; ++n) {
        beats.push_back(kFirst + (n * 22'050.0));
    }
    const auto grid = [](double bpm, double first_beat) {
        return std::optional{analysis::Grid{.bpm = bpm, .first_beat = first_beat}};
    };
    CHECK(grid_on_beats(grid(120.0, kFirst), 120.0, beats, kRate));
    CHECK(grid_on_beats(grid(120.0, kFirst + (0.009 * kRate)), 120.0, beats, kRate));
    CHECK(grid_on_beats(grid(120.0, kFirst - (0.009 * kRate)), 120.0, beats, kRate));
    CHECK(!grid_on_beats(grid(120.0, kFirst + (0.011 * kRate)), 120.0, beats, kRate));
    // The first beat of a grid may be any line's.
    CHECK(grid_on_beats(grid(120.0, kFirst + (5 * 22'050.0)), 120.0, beats, kRate));
    // 0.2% fast: outside 0.1%, and it drifts 240 ms over two minutes.
    CHECK(!grid_on_beats(grid(120.24, kFirst), 120.0, beats, kRate));
    // 0.05% fast over two minutes drifts 60 ms: within the tempo, off the beats.
    CHECK(!grid_on_beats(grid(120.06, kFirst), 120.0, beats, kRate));
    // Half or twice the tempo, in phase.
    CHECK(grid_on_beats(grid(60.0, kFirst), 120.0, beats, kRate));
    CHECK(grid_on_beats(grid(240.0, kFirst), 120.0, beats, kRate));
    // Two thirds of it isn't a level of the grid.
    CHECK(!grid_on_beats(grid(80.0, kFirst), 120.0, beats, kRate));
    CHECK(!grid_on_beats(std::nullopt, 120.0, beats, kRate));
}

} // namespace
} // namespace ks::bpm_evaluation
