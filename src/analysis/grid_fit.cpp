// SPDX-License-Identifier: GPL-3.0-or-later
#include "grid_fit.h"

#include <ks/analysis/grid.h>
#include <ks/ipc/messages.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace ks::analysis {

namespace {

/// The periods tried are within this fraction of the chosen one.
constexpr double kSearch = 0.015;

/// Neighbouring periods differ by one step over the whole track, but never by
/// less than this fraction: so the periods tried are at most 1,500, however
/// long the track is.
constexpr double kFinestSpacing = 2e-5;

/// How many times the best of them is refined.
constexpr int kRounds = 3;

/// The phases of a period are divided into at least this many bins a step,
/// and at least kMinBins in all. Sharing an onset between two bins spreads
/// it by an amount that depends on where it falls: coarse bins find the best
/// period, but refining it takes finer ones, or that moves the peak by more
/// than 0.002% in a track of 30 s.
constexpr double kSearchBins = 4.0;
constexpr double kRefineBins = 16.0;
constexpr double kMinBins = 16.0;

/// The Gaussian a line collects onsets with: its standard deviation, in
/// steps, and where it's cut off, in standard deviations.
constexpr double kLineWidth = 0.6;
constexpr double kLineReach = 3.0;

/// True if `value` is from `low` to `high`; false for NaN.
bool in_range(double value, double low, double high) noexcept {
    return value >= low && value <= high;
}

/// The highest point of the parabola through three evenly spaced values, the
/// middle one the largest.
struct Peak {
    /// From the middle one, in spacings: -0.5 to 0.5.
    double offset = 0.0;
    double height = 0.0;
};

Peak peak_of(double before, double middle, double after) noexcept {
    const double curvature = before - (2.0 * middle) + after;
    if (!(curvature < 0.0)) {
        return Peak{.offset = 0.0, .height = middle};
    }
    const double offset = std::clamp(0.5 * (before - after) / curvature, -0.5, 0.5);
    return Peak{.offset = offset, .height = middle - (0.25 * (before - after) * offset)};
}

/// The best phase of one period.
struct Fit {
    double period = 0.0;
    /// Where a line is, in steps: within a bin of 0 to `period`.
    double phase = 0.0;
    /// The onset its lines collect.
    double collected = 0.0;
};

/// Folds a track's onsets at one period after another.
class Folder {
public:
    explicit Folder(std::span<const double> onsets) {
        double largest = 0.0;
        for (const double value : onsets) {
            if (std::isfinite(value)) {
                largest = std::max(largest, value);
            }
        }
        // Most of the onset function is 0, so only the rest is kept, as a
        // fraction of the largest, so that no sum overflows.
        for (std::size_t i = 0; i < onsets.size(); ++i) {
            if (onsets[i] > 0.0 && std::isfinite(onsets[i])) {
                onsets_.push_back({.at = static_cast<double>(i), .size = onsets[i] / largest});
            }
        }
    }

    [[nodiscard]] bool empty() const noexcept { return onsets_.empty(); }

    /// The best phase of `period`, with at least `bins_per_step` bins a step.
    Fit fit(double period, double bins_per_step) {
        const double count = std::max(kMinBins, std::ceil(period * bins_per_step));
        const auto bins = static_cast<std::size_t>(count);
        const double width = period / count;
        fold(period, bins);

        const auto reach = std::min(
            bins / 2, static_cast<std::size_t>(std::ceil(kLineReach * kLineWidth / width)));
        smooth(bins, reach, width);

        const auto best = static_cast<std::size_t>(
            std::distance(smoothed_.begin(), std::ranges::max_element(smoothed_)));
        const Peak peak = peak_of(smoothed_[(best + bins - 1) % bins], smoothed_[best],
                                  smoothed_[(best + 1) % bins]);
        return Fit{.period = period,
                   .phase = (static_cast<double>(best) + peak.offset) * width,
                   .collected = peak.height};
    }

private:
    struct Onset {
        double at;
        double size;
    };

    /// Adds each onset to the two bins nearest to its phase.
    void fold(double period, std::size_t bins) {
        const auto count = static_cast<double>(bins);
        // One more than there are, for the last bin's share of the first.
        folded_.assign(bins + 1, 0.0);
        for (const Onset& onset : onsets_) {
            const double periods = onset.at / period;
            const double phase =
                (periods - static_cast<double>(static_cast<std::int64_t>(periods))) * count;
            const std::size_t bin = std::min(bins - 1, static_cast<std::size_t>(phase));
            const double share = phase - static_cast<double>(bin);
            folded_[bin] += onset.size * (1.0 - share);
            folded_[bin + 1] += onset.size * share;
        }
        folded_.front() += folded_.back();
        folded_.pop_back();
    }

    /// Weights the bins up to `reach` away from each one by the Gaussian,
    /// around the circle.
    void smooth(std::size_t bins, std::size_t reach, double width) {
        weights_.clear();
        double total = 0.0;
        for (std::size_t i = 0; i <= 2 * reach; ++i) {
            const double steps = (static_cast<double>(i) - static_cast<double>(reach)) * width;
            const double deviations = steps / kLineWidth;
            weights_.push_back(std::exp(-0.5 * deviations * deviations));
            total += weights_.back();
        }
        around_.clear();
        for (std::size_t i = 0; i < bins + (2 * reach); ++i) {
            around_.push_back(folded_[(i + bins - reach) % bins]);
        }
        smoothed_.clear();
        for (std::size_t bin = 0; bin < bins; ++bin) {
            double sum = 0.0;
            for (std::size_t i = 0; i < weights_.size(); ++i) {
                sum += weights_[i] * around_[bin + i];
            }
            smoothed_.push_back(sum / total);
        }
    }

    std::vector<Onset> onsets_;
    // Kept between periods, so that each isn't allocated again.
    std::vector<double> folded_;
    std::vector<double> weights_;
    std::vector<double> around_;
    std::vector<double> smoothed_;
};

/// The best fit of the periods within kSearch of `period`. `steps` is the
/// track's length.
Fit best_fit(Folder& folder, double period, double steps) {
    // Evenly spaced, `period` in the middle.
    const double each_side = std::ceil(kSearch / std::max(1.0 / steps, kFinestSpacing));
    const auto count = static_cast<int>(each_side);
    const double spacing = kSearch / each_side;
    double most = 0.0;
    double best_change = 0.0;
    for (int i = -count; i <= count; ++i) {
        const double change = spacing * i;
        const Fit fit = folder.fit(period * (1.0 + change), kSearchBins);
        if (fit.collected > most) {
            most = fit.collected;
            best_change = change;
        }
    }

    // The true period is between the ones tried. What's collected changes so
    // little near its peak that rounding would decide between closer ones, so
    // this looks for the peak of the parabola through three that are well
    // apart, and again around that peak, where the three are balanced.
    const double apart = std::min(spacing, 1.0 / steps);
    const auto fit_at = [&](double change) {
        return folder.fit(period * (1.0 + change), kRefineBins);
    };
    Fit best = fit_at(best_change);
    for (int round = 0; round < kRounds; ++round) {
        const Peak peak = peak_of(fit_at(best_change - apart).collected, best.collected,
                                  fit_at(best_change + apart).collected);
        best_change = std::clamp(best_change + (peak.offset * apart), -kSearch, kSearch);
        best = fit_at(best_change);
    }
    return best;
}

} // namespace

std::optional<Grid> fit_grid(std::span<const double> onsets, double period, double steps_per_second,
                             std::size_t step, std::uint64_t frames) {
    // Refused here if no period near it can be in bounds, which also bounds
    // the bins. A period that isn't a number, or not above 0, fails too.
    const double chosen = 60.0 * steps_per_second / period;
    if (!in_range(chosen, ipc::kMinAnalysisBpm * (1.0 - kSearch),
                  ipc::kMaxAnalysisBpm * (1.0 + kSearch))) {
        return std::nullopt;
    }
    Folder folder{onsets};
    if (folder.empty()) {
        return std::nullopt;
    }
    const Fit fit = best_fit(folder, period, static_cast<double>(onsets.size()));
    if (!(fit.collected > 0.0)) {
        return std::nullopt;
    }

    const double bpm = 60.0 * steps_per_second / fit.period;
    if (!in_range(bpm, ipc::kMinAnalysisBpm, ipc::kMaxAnalysisBpm)) {
        return std::nullopt;
    }
    // The earliest line at or after frame 0.
    double first = std::fmod(fit.phase, fit.period);
    if (first < 0.0) {
        first += fit.period;
    }
    const double first_beat = first * static_cast<double>(step);
    if (!in_range(first_beat, 0.0, static_cast<double>(frames))) {
        return std::nullopt;
    }
    return Grid{.bpm = bpm, .first_beat = first_beat};
}

} // namespace ks::analysis
