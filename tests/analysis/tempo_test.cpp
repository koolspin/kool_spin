// SPDX-License-Identifier: GPL-3.0-or-later
//
// The onset function and the tempo (specs/bpm-tuning/spec.md requirements 1,
// 2, and 5), on made-up detection functions.

#include "tempo.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <initializer_list>
#include <limits>
#include <optional>
#include <span>
#include <vector>

namespace {

using Catch::Matchers::WithinAbs;
using Catch::Matchers::WithinRel;

/// The detection function's steps per second at 44.1 and 48 kHz.
constexpr double kStepsAt44100 = 44'100.0 / 512.0;
constexpr double kStepsAt48000 = 48'000.0 / 557.0;

/// An onset, at `beat` beats from the start of a pattern.
struct Hit {
    double beat;
    double size;
};

/// A detection function of `seconds` with a floor of 1 and an onset, spread
/// over a few steps, at each of `hits` in every `cycle` beats.
std::vector<double> pattern(double bpm, double steps_per_second, double seconds, double cycle,
                            std::initializer_list<Hit> hits) {
    std::vector<double> result(static_cast<std::size_t>(seconds * steps_per_second), 1.0);
    const double period = 60.0 * steps_per_second / bpm;
    const auto length = static_cast<double>(result.size());
    for (int repeat = 0; repeat * cycle * period < length; ++repeat) {
        for (const Hit& hit : hits) {
            const double centre = ((repeat * cycle) + hit.beat) * period;
            for (double at = std::max(0.0, std::ceil(centre - 4.0));
                 at <= centre + 4.0 && at < length; at += 1.0) {
                const double distance = at - centre;
                result[static_cast<std::size_t>(at)] +=
                    hit.size * std::exp(-0.5 * distance * distance);
            }
        }
    }
    return result;
}

/// The same, with only an onset on each beat.
std::vector<double> beats_at(double bpm, double steps_per_second, double seconds) {
    return pattern(bpm, steps_per_second, seconds, 1.0, {{.beat = 0.0, .size = 10.0}});
}

/// The tempo found in `detection`, in BPM.
std::optional<double> tempo_of(std::span<const double> detection, double steps_per_second) {
    const std::vector<double> found = ks::analysis::onsets(detection, steps_per_second);
    const std::vector<double> correlation = ks::analysis::autocorrelation(found, steps_per_second);
    const std::optional<double> period = ks::analysis::choose_tempo(correlation, steps_per_second);
    if (!period) {
        return std::nullopt;
    }
    return 60.0 * steps_per_second / *period;
}

bool all_finite(std::span<const double> values) {
    return std::ranges::all_of(values, [](double value) { return std::isfinite(value); });
}

} // namespace

TEST_CASE("Tempo: onsets are what rises above the local mean") {
    // At 10 steps a second, the mean is over the value and two on each side.
    const std::vector<double> detection{0.0, 0.0, 0.0, 10.0, 0.0, 0.0, 0.0, 4.0};
    const std::vector<double> found = ks::analysis::onsets(detection, 10.0);
    REQUIRE(found.size() == detection.size());
    for (const std::size_t i : {0U, 1U, 2U, 4U, 5U, 6U}) {
        CAPTURE(i);
        CHECK(found[i] == 0.0);
    }
    CHECK_THAT(found[3], WithinAbs(8.0, 1e-12));
    // The mean is cut short at the end: 4 over three values.
    CHECK_THAT(found[7], WithinAbs(4.0 - (4.0 / 3.0), 1e-12));
}

TEST_CASE("Tempo: the autocorrelation is normalized and no longer than needed") {
    const std::vector<double> detection = beats_at(120.0, kStepsAt44100, 60.0);
    const std::vector<double> correlation = ks::analysis::autocorrelation(
        ks::analysis::onsets(detection, kStepsAt44100), kStepsAt44100);
    // Eight periods at 60 BPM are 689.06 steps.
    REQUIRE(correlation.size() == 692);
    CHECK_THAT(correlation.front(), WithinAbs(1.0, 1e-12));
    CHECK(std::ranges::all_of(correlation,
                              [](double value) { return std::abs(value) <= 1.0 + 1e-12; }));
    // The mean is taken out, so between beats the correlation is below 0.
    CHECK(correlation[21] < 0.0);
    CHECK(correlation[43] > 0.8);

    // A track shorter than that has a lag for each of its values.
    const std::vector<double> few{0.0, 1.0, 0.0, 0.0};
    CHECK(ks::analysis::autocorrelation(few, kStepsAt44100).size() == few.size());
}

TEST_CASE("Tempo: a beat's tempo is found") {
    const double steps_per_second = GENERATE(kStepsAt44100, kStepsAt48000);
    const double bpm = GENERATE(90.0, 100.0, 113.7, 126.0, 140.0, 150.3, 174.0);
    CAPTURE(steps_per_second, bpm);
    const std::optional<double> found =
        tempo_of(beats_at(bpm, steps_per_second, 60.0), steps_per_second);
    REQUIRE(found.has_value());
    CHECK_THAT(found.value_or(0.0), WithinRel(bpm, 0.005));
}

TEST_CASE("Tempo: a dotted pattern isn't found at two or four thirds") {
    const double steps_per_second = GENERATE(kStepsAt44100, kStepsAt48000);
    CAPTURE(steps_per_second);

    // Each has a hit on every beat, and weaker ones a dotted note apart, at a
    // tempo where the weight favours the wrong answer. Without the penalty,
    // both are found wrong.
    const std::optional<double> two_thirds = tempo_of(pattern(160.0, steps_per_second, 60.0, 3.0,
                                                              {{.beat = 0.0, .size = 17.0},
                                                               {.beat = 1.0, .size = 10.0},
                                                               {.beat = 1.5, .size = 7.0},
                                                               {.beat = 2.0, .size = 10.0}}),
                                                      steps_per_second);
    CHECK_THAT(two_thirds.value_or(0.0), WithinRel(160.0, 0.005));

    const std::optional<double> four_thirds = tempo_of(pattern(100.0, steps_per_second, 60.0, 3.0,
                                                               {{.beat = 0.0, .size = 15.0},
                                                                {.beat = 0.75, .size = 5.0},
                                                                {.beat = 1.0, .size = 10.0},
                                                                {.beat = 1.5, .size = 5.0},
                                                                {.beat = 2.0, .size = 10.0},
                                                                {.beat = 2.25, .size = 5.0}}),
                                                       steps_per_second);
    CHECK_THAT(four_thirds.value_or(0.0), WithinRel(100.0, 0.005));
}

TEST_CASE("Tempo: no rhythm gives no tempo") {
    for (const std::size_t length : {0U, 1U, 2U, 5'000U}) {
        for (const double value : {0.0, 1.0}) {
            CAPTURE(length, value);
            const std::vector<double> detection(length, value);
            const std::vector<double> found = ks::analysis::onsets(detection, kStepsAt44100);
            CHECK(found == std::vector<double>(length, 0.0));
            CHECK(ks::analysis::autocorrelation(found, kStepsAt44100).empty());
            // Not CHECK_FALSE, here or below: around a loop, clang-analyzer
            // takes its flags for an enum value out of range
            // (optin.core.EnumCastOutOfRange).
            CHECK(!tempo_of(detection, kStepsAt44100).has_value());
        }
    }
    CHECK(!ks::analysis::choose_tempo({}, kStepsAt44100).has_value());
}

TEST_CASE("Tempo: very large values give nothing that isn't finite") {
    const double size = GENERATE(1e100, 1e160, std::numeric_limits<double>::max() / 20.0);
    CAPTURE(size);
    std::vector<double> detection = beats_at(126.0, kStepsAt44100, 30.0);
    for (double& value : detection) {
        value *= size;
    }
    const std::vector<double> found = ks::analysis::onsets(detection, kStepsAt44100);
    CHECK(found.size() == detection.size());
    CHECK(all_finite(found));
    const std::vector<double> correlation = ks::analysis::autocorrelation(found, kStepsAt44100);
    CHECK(all_finite(correlation));
    const std::optional<double> tempo = tempo_of(detection, kStepsAt44100);
    if (tempo) {
        CHECK(std::isfinite(*tempo));
        CHECK(*tempo >= 59.99);
        CHECK(*tempo <= 200.01);
    }
}
