// SPDX-License-Identifier: GPL-3.0-or-later
//
// What the tempo's fuzz target checks (specs/bpm-tuning/spec.md requirement
// 5): that whatever the detection function, the onsets, the autocorrelation,
// the tempo, and the grid are finite and in range. The analyzer's own fuzz
// target has inputs too short to have beats, so this one calls the functions
// directly. An ordinary test runs the same checks in every preset.
#pragma once

#include <ks/analysis/grid.h>

#include "grid_fit.h"
#include "tempo.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace ks::analysis::test {

/// The most values the detection function made from an input has: more than
/// three times what beats need, and few enough for thousands of inputs.
inline constexpr std::size_t kMostValues = 2'048;

/// The double in the first 8 bytes of `bytes`, which has at least 8; 0 if
/// it's not finite, as the analyzer makes the detection function's values.
inline double finite_double(std::span<const std::byte> bytes) {
    std::array<std::byte, sizeof(double)> raw{};
    std::ranges::copy(bytes.first(raw.size()), raw.begin());
    const auto value = std::bit_cast<double>(raw);
    return std::isfinite(value) ? value : 0.0;
}

/// True if a grid of a track of `frames` frames is in bounds, or there's none.
inline bool grid_in_bounds(const std::optional<Grid>& grid, std::uint64_t frames) {
    return !grid || (grid->bpm >= 10.0 && grid->bpm <= 1'000.0 && grid->first_beat >= 0.0 &&
                     grid->first_beat <= static_cast<double>(frames));
}

/// Makes a detection function from `input`, and checks what's found in it.
/// The input is the rate (1 byte), whether its values are bytes or doubles
/// (1 byte), the number of values (2 bytes), a period to fit a grid to
/// whatever the tempo (8 bytes), and then the values, repeated until there
/// are enough.
inline bool tempo_checks_hold(std::span<const std::byte> input) {
    constexpr std::array kRates{8'000U, 22'050U, 44'100U, 48'000U, 88'200U, 96'000U, 192'000U};
    constexpr std::size_t kHeader = 12;
    if (input.size() < kHeader) {
        return true;
    }
    const auto byte_at = [&](std::size_t i) { return std::to_integer<std::size_t>(input[i]); };
    const std::uint32_t rate = std::span{kRates}[byte_at(0) % kRates.size()];
    const bool doubles = byte_at(1) % 2 == 1;
    const std::size_t count = (byte_at(2) + (256 * byte_at(3))) % (kMostValues + 1);
    const double any_period = finite_double(input.subspan(4));
    const std::span<const std::byte> body = input.subspan(kHeader);

    std::vector<double> values;
    if (doubles) {
        for (std::size_t i = 0; i + sizeof(double) <= body.size(); i += sizeof(double)) {
            values.push_back(finite_double(body.subspan(i)));
        }
    } else {
        for (const std::byte value : body) {
            values.push_back(static_cast<double>(std::to_integer<int>(value)));
        }
    }
    std::vector<double> detection;
    detection.reserve(count);
    for (std::size_t i = 0; i < count && !values.empty(); ++i) {
        detection.push_back(values[i % values.size()]);
    }

    // As the analyzer's step.
    const auto step = static_cast<std::size_t>(std::lround(rate * 0.01161));
    const double steps_per_second = static_cast<double>(rate) / static_cast<double>(step);
    const std::uint64_t frames = detection.size() * step;

    const std::vector<double> found = onsets(detection, steps_per_second);
    if (found.size() != detection.size() || !std::ranges::all_of(found, [](double value) {
            return std::isfinite(value) && value >= 0.0;
        })) {
        return false;
    }
    const std::vector<double> correlation = autocorrelation(found, steps_per_second);
    if (correlation.size() > found.size() ||
        !std::ranges::all_of(correlation, [](double value) { return std::isfinite(value); })) {
        return false;
    }
    if (!grid_in_bounds(fit_grid(found, any_period, steps_per_second, step, frames), frames)) {
        return false;
    }
    const std::optional<double> period = choose_tempo(correlation, steps_per_second);
    if (!period) {
        return true;
    }
    const double tempo = 60.0 * steps_per_second / *period;
    const bool tempo_in_bounds = tempo >= 59.99 && tempo <= 200.01;
    if (!tempo_in_bounds) {
        return false;
    }
    const std::optional<Grid> grid = fit_grid(found, *period, steps_per_second, step, frames);
    // The period is within 1.5% of the chosen one.
    return grid_in_bounds(grid, frames) &&
           (!grid || std::abs((tempo / grid->bpm) - 1.0) <= 0.015 + 1e-9);
}

} // namespace ks::analysis::test
