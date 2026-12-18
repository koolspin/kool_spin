// SPDX-License-Identifier: GPL-3.0-or-later
#include "scoring.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace ks::bpm_evaluation {

namespace {

bool within(double tempo, double target, double tolerance) {
    return std::abs(tempo - target) <= tolerance * target;
}

} // namespace

std::optional<double> scored_tempo(const std::optional<analysis::Grid>& grid,
                                   analysis::BpmRange range) {
    if (!grid) {
        return std::nullopt;
    }
    return analysis::fold(*grid, range).bpm;
}

bool accuracy1(std::optional<double> tempo, double annotated) {
    return tempo && within(*tempo, annotated, kTempoTolerance);
}

bool accuracy2(std::optional<double> tempo, double annotated) {
    if (!tempo) {
        return false;
    }
    constexpr std::array kFactors{1.0, 2.0, 3.0, 1.0 / 2.0, 1.0 / 3.0};
    for (const double factor : kFactors) {
        if (within(*tempo, factor * annotated, kTempoTolerance)) {
            return true;
        }
    }
    return false;
}

bool grid_on_beats(const std::optional<analysis::Grid>& grid, double true_bpm,
                   std::span<const double> beats, std::uint32_t rate) {
    if (!grid || !(grid->bpm > 0.0) || !std::isfinite(grid->bpm)) {
        return false;
    }
    constexpr std::array kLevels{1.0, 2.0, 1.0 / 2.0};
    std::optional<double> bpm;
    for (const double level : kLevels) {
        if (within(grid->bpm * level, true_bpm, kGridTempoTolerance)) {
            bpm = grid->bpm * level;
            break;
        }
    }
    if (!bpm) {
        return false;
    }
    const double period = 60.0 * static_cast<double>(rate) / *bpm;
    const double tolerance = kGridBeatToleranceSeconds * static_cast<double>(rate);
    const double first_beat = grid->first_beat;
    return std::ranges::all_of(beats, [&](double beat) {
        const double lines = (beat - first_beat) / period;
        const double distance = std::abs(lines - std::round(lines)) * period;
        return distance <= tolerance;
    });
}

} // namespace ks::bpm_evaluation
