// SPDX-License-Identifier: GPL-3.0-or-later
//
// The grid fitted to a track's onsets (specs/bpm-tuning/spec.md requirements 3
// and 5), on made-up onset functions.

#include "grid_fit.h"

#include <ks/analysis/grid.h>

#include "tempo_checks.h"
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <vector>

namespace {

constexpr std::size_t kStep = 512;
constexpr double kStepsPerSecond = 44'100.0 / 512.0;

/// An onset function of `count` steps, with an onset spread over a few steps
/// at `phase` and every `period` steps after it, and one of size `off_beat`
/// halfway between.
std::vector<double> train(std::size_t count, double period, double phase, double off_beat = 0.0) {
    std::vector<double> result(count, 0.0);
    const auto length = static_cast<double>(count);
    for (int half = 0; phase + (half * period / 2.0) < length; ++half) {
        const double size = half % 2 == 0 ? 1.0 : off_beat;
        const double centre = phase + (half * period / 2.0);
        for (double at = std::max(0.0, std::ceil(centre - 3.0)); at <= centre + 3.0 && at < length;
             at += 1.0) {
            const double distance = at - centre;
            result[static_cast<std::size_t>(at)] += size * std::exp(-0.5 * distance * distance);
        }
    }
    return result;
}

std::optional<ks::analysis::Grid> fit(std::span<const double> onsets, double period) {
    return ks::analysis::fit_grid(onsets, period, kStepsPerSecond, kStep, onsets.size() * kStep);
}

/// Checks that `onsets`' grid, from a chosen period that's off by `error`, is
/// the one of `period` and `phase`: within 0.002% in period, and a fifth of a
/// step in phase, at the start.
void check_recovered(std::span<const double> onsets, double period, double phase, double error) {
    const ks::analysis::Grid grid =
        fit(onsets, period * (1.0 + error)).value_or(ks::analysis::Grid{});
    REQUIRE(grid.bpm > 0.0);
    const double found_period = 60.0 * kStepsPerSecond / grid.bpm;
    const double found_phase = grid.first_beat / static_cast<double>(kStep);
    CAPTURE(found_period, found_phase);
    CHECK(std::abs((found_period / period) - 1.0) <= 2e-5);
    // Around the circle: a line just before frame 0 is one just before the
    // period too.
    CHECK(std::abs(std::remainder(found_phase - phase, period)) <= 0.2);
}

/// The steps in `seconds`.
std::size_t steps_in(double seconds) {
    return static_cast<std::size_t>(seconds * kStepsPerSecond);
}

} // namespace

TEST_CASE("Grid fit: the period and the phase are recovered") {
    const double seconds = GENERATE(30.0, 360.0);
    const double bpm = GENERATE(62.3, 120.0, 126.0, 174.37);
    const double error = GENERATE(-0.01, 0.0, 0.0037, 0.01);
    const double period = 60.0 * kStepsPerSecond / bpm;
    const double phase = 0.31 * period;
    CAPTURE(seconds, bpm, error, period, phase);

    std::vector<double> onsets = train(steps_in(seconds), period, phase);
    check_recovered(onsets, period, phase, error);

    // A break: the middle third is silent.
    const auto third = static_cast<std::ptrdiff_t>(onsets.size() / 3);
    std::fill(onsets.begin() + third, onsets.end() - third, 0.0);
    check_recovered(onsets, period, phase, error);
}

TEST_CASE("Grid fit: weaker off-beats don't move the grid") {
    const double seconds = GENERATE(30.0, 360.0);
    const double period = 60.0 * kStepsPerSecond / 128.0;
    const double phase = 0.8 * period;
    CAPTURE(seconds);
    check_recovered(train(steps_in(seconds), period, phase, 0.6), period, phase, -0.007);
}

TEST_CASE("Grid fit: the first beat is the earliest line in the track") {
    // The first onset is in the second bar: the grid still starts in the
    // first period.
    const double period = 60.0 * kStepsPerSecond / 126.0;
    const std::vector<double> onsets = train(steps_in(60.0), period, 6.25 * period);
    check_recovered(onsets, period, 0.25 * period, 0.005);

    const double first =
        fit(onsets, period).value_or(ks::analysis::Grid{.first_beat = -1.0}).first_beat;
    CHECK(first >= 0.0);
    CHECK(first < period * static_cast<double>(kStep));
}

TEST_CASE("Grid fit: a grid out of bounds is none") {
    const std::vector<double> onsets = train(steps_in(60.0), 41.0, 10.0);
    const auto period_at = [](double bpm) { return 60.0 * kStepsPerSecond / bpm; };
    CHECK(fit(onsets, period_at(126.0)).has_value());
    for (const double bpm : {9.0, 1'100.0}) {
        CAPTURE(bpm);
        CHECK(!fit(onsets, period_at(bpm)).has_value());
    }
    for (const double period : {0.0, -41.0, std::numeric_limits<double>::infinity(),
                                std::numeric_limits<double>::quiet_NaN()}) {
        CAPTURE(period);
        CHECK(!fit(onsets, period).has_value());
    }

    // The chosen tempo is just inside the bounds, and the one fitted outside.
    const std::vector<double> slow = train(steps_in(120.0), period_at(9.95), 10.0);
    CHECK(!fit(slow, period_at(10.05)).has_value());
    const std::vector<double> fast = train(steps_in(60.0), period_at(1'008.0), 1.0);
    CHECK(!fit(fast, period_at(998.0)).has_value());

    // The first beat is at about step 10, after the end of 5 steps' frames.
    CHECK(!ks::analysis::fit_grid(onsets, 41.0, kStepsPerSecond, kStep, 5 * kStep).has_value());
}

TEST_CASE("Grid fit: no onsets give no grid") {
    for (const std::size_t length : {0U, 1U, 2U, 5'000U}) {
        CAPTURE(length);
        CHECK(!fit(std::vector<double>(length, 0.0), 41.0).has_value());
    }
    // One onset has a grid through it.
    const std::vector<double> one{0.0, 0.0, 1.0, 0.0};
    const ks::analysis::Grid grid =
        ks::analysis::fit_grid(one, 41.0, kStepsPerSecond, kStep, 4 * kStep)
            .value_or(ks::analysis::Grid{});
    CHECK(std::abs((grid.first_beat / static_cast<double>(kStep)) - 2.0) <= 0.2);
}

TEST_CASE("Grid fit: the size of the onsets doesn't matter") {
    const std::vector<double> onsets = train(steps_in(30.0), 41.0, 10.0);
    const ks::analysis::Grid expected = fit(onsets, 41.2).value_or(ks::analysis::Grid{});
    REQUIRE(expected.bpm > 0.0);
    // Powers of two, so that no value is rounded, up to a sum that overflows.
    for (const double size : {0x1p-900, 0x1p+1023}) {
        CAPTURE(size);
        std::vector<double> scaled = onsets;
        for (double& value : scaled) {
            value *= size;
        }
        CHECK(fit(scaled, 41.2) == std::optional{expected});
    }
}

TEST_CASE("Tempo: the fuzz target's checks") {
    using ks::analysis::test::tempo_checks_hold;
    CHECK(tempo_checks_hold({}));

    // Each rate, with small values, and with any double.
    for (std::uint8_t rate = 0; rate < 7; ++rate) {
        for (const bool doubles : {false, true}) {
            CAPTURE(rate, doubles);
            std::vector<std::byte> input{std::byte{rate}, doubles ? std::byte{1} : std::byte{0},
                                         std::byte{0xFF}, std::byte{0x0F}};
            const auto chosen = std::bit_cast<std::array<std::byte, 8>>(41.0);
            input.insert(input.end(), chosen.begin(), chosen.end());
            if (!doubles) {
                for (int i = 0; i < 43; ++i) {
                    input.push_back(std::byte{static_cast<std::uint8_t>(i == 7 ? 200 : i % 3)});
                }
            } else {
                for (const double value : {0.0, 1.0, -3.0, std::numeric_limits<double>::max(),
                                           std::numeric_limits<double>::denorm_min(),
                                           std::numeric_limits<double>::quiet_NaN(),
                                           std::numeric_limits<double>::infinity(), 1e200}) {
                    const auto bytes = std::bit_cast<std::array<std::byte, 8>>(value);
                    input.insert(input.end(), bytes.begin(), bytes.end());
                }
            }
            CHECK(tempo_checks_hold(input));
        }
    }
}
