// SPDX-License-Identifier: GPL-3.0-or-later
#include "tempo.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <optional>
#include <span>
#include <vector>

namespace ks::analysis {

namespace {

// The method's constants (requirement 2), which the tuning tasks may change.

/// The width of the local mean taken from the detection function, in seconds.
constexpr double kLocalMeanSeconds = 0.4;

/// The tempos tried, in BPM, each at most this ratio above the one before.
constexpr double kLowestTempo = 60.0;
constexpr double kHighestTempo = 200.0;
constexpr double kTempoRatio = 1.001;

/// A tempo gains the autocorrelation at these multiples of its period: a
/// beat, half a bar, a bar, and two bars.
constexpr std::array kRepeats{1.0, 2.0, 4.0, 8.0};
constexpr double kLongestRepeat = 8.0;

/// It loses this much of the autocorrelation at these multiples, which are
/// beats of the true tempo when the one tried is two thirds or four thirds
/// of it.
constexpr std::array kPenalized{2.0 / 3.0, 4.0 / 3.0};
constexpr double kPenalty = 0.5;

/// The log-normal weight that settles between a tempo and its double: its
/// centre in BPM, and its standard deviation in octaves.
constexpr double kWeightCentre = 130.0;
constexpr double kWeightOctaves = 0.6;

/// The autocorrelation at `lag`, at least 0, between its two nearest whole
/// lags; 0 past the end.
double at_lag(std::span<const double> autocorrelation, double lag) noexcept {
    const double whole = std::floor(lag);
    if (!(whole + 1.0 < static_cast<double>(autocorrelation.size()))) {
        return 0.0;
    }
    const auto index = static_cast<std::size_t>(whole);
    return std::lerp(autocorrelation[index], autocorrelation[index + 1], lag - whole);
}

double weight_of(double bpm) noexcept {
    const double deviations = std::log2(bpm / kWeightCentre) / kWeightOctaves;
    return std::exp(-0.5 * deviations * deviations);
}

} // namespace

std::vector<double> onsets(std::span<const double> detection, double steps_per_second) {
    // sums[i] is the sum of the values before i.
    std::vector<double> sums;
    sums.reserve(detection.size() + 1);
    double sum = 0.0;
    sums.push_back(sum);
    for (const double value : detection) {
        sum += value;
        sums.push_back(sum);
    }

    // The mean is centred on the value, and cut short at the track's ends.
    const auto reach =
        static_cast<std::size_t>(std::lround(kLocalMeanSeconds / 2.0 * steps_per_second));
    std::vector<double> result;
    result.reserve(detection.size());
    for (std::size_t i = 0; i < detection.size(); ++i) {
        const std::size_t from = i - std::min(i, reach);
        const std::size_t to = std::min(detection.size(), i + reach + 1);
        const double mean = (sums[to] - sums[from]) / static_cast<double>(to - from);
        const double above = detection[i] - mean;
        // The sums of very large values can overflow.
        result.push_back(std::isfinite(above) && above > 0.0 ? above : 0.0);
    }
    return result;
}

std::vector<double> autocorrelation(std::span<const double> onsets, double steps_per_second) {
    double sum = 0.0;
    for (const double value : onsets) {
        sum += value;
    }
    const double mean = sum / static_cast<double>(onsets.size());
    std::vector<double> centred;
    centred.reserve(onsets.size());
    double energy = 0.0;
    for (const double value : onsets) {
        centred.push_back(value - mean);
        energy += centred.back() * centred.back();
    }
    // Not finite: no onsets, or sums that overflowed.
    if (!std::isfinite(energy) || energy <= 0.0) {
        return {};
    }

    // Up to the longest lag at the slowest tempo, and the one after it, to
    // interpolate.
    const double longest = kLongestRepeat * 60.0 / kLowestTempo * steps_per_second;
    const std::size_t lags =
        std::min(centred.size(), static_cast<std::size_t>(std::ceil(longest)) + 2);
    std::vector<double> result;
    result.reserve(lags);
    for (std::size_t lag = 0; lag < lags; ++lag) {
        const auto later = std::span{centred}.subspan(lag);
        double products = 0.0;
        for (std::size_t i = 0; i < later.size(); ++i) {
            products += centred[i] * later[i];
        }
        result.push_back(products / energy);
    }
    return result;
}

std::optional<double> choose_tempo(std::span<const double> autocorrelation,
                                   double steps_per_second) {
    // Equal ratios from the lowest tempo to the highest, both included.
    const double octaves = std::log2(kHighestTempo / kLowestTempo);
    const auto intervals = static_cast<int>(std::ceil(octaves / std::log2(kTempoRatio)));
    std::optional<double> best;
    double best_score = 0.0;
    for (int i = 0; i <= intervals; ++i) {
        const double bpm = kLowestTempo * std::exp2(octaves * i / intervals);
        const double period = 60.0 * steps_per_second / bpm;
        double score = 0.0;
        for (const double multiple : kRepeats) {
            score += at_lag(autocorrelation, multiple * period);
        }
        for (const double multiple : kPenalized) {
            score -= kPenalty * at_lag(autocorrelation, multiple * period);
        }
        score *= weight_of(bpm);
        if (score > best_score) {
            best_score = score;
            best = period;
        }
    }
    return best;
}

} // namespace ks::analysis
