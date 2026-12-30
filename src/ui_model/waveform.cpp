// SPDX-License-Identifier: GPL-3.0-or-later

#include <ks/ui_model/waveform.h>

#include <ks/analysis/grid.h>
#include <ks/analysis/results.h>
#include <ks/client/snapshot.h>
#include <ks/ipc/analysis_segment.h>
#include <ks/ipc/state.h>
#include <ks/ipc/track_segment.h>

#include "waveform_parts.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <limits>
#include <optional>
#include <span>
#include <string>

namespace ks::ui_model {

namespace {

/// The most points of a level to a pixel.
constexpr double kMaxPointsPerPixel = 2.0;

/// Positions beyond this many frames are all alike: no track is as long.
constexpr double kFarthest = 4.0 * static_cast<double>(ipc::kMaxTrackFrames);

} // namespace

ipc::WaveformPoint higher(ipc::WaveformPoint a, ipc::WaveformPoint b) noexcept {
    return {.low = std::max(a.low, b.low),
            .mid = std::max(a.mid, b.mid),
            .high = std::max(a.high, b.high)};
}

double track_length(const client::DeckInfo& deck) noexcept {
    if (deck.complete) {
        return static_cast<double>(deck.frames_ready);
    }
    return deck.track_frames < ipc::kMaxTrackFrames ? static_cast<double>(deck.track_frames)
                                                    : std::numeric_limits<double>::infinity();
}

std::optional<RowScale> row_scale(const client::DeckInfo& deck, std::optional<double> position,
                                  int span, double width) noexcept {
    const auto sample_rate = static_cast<double>(deck.track_sample_rate);
    if (!position || !std::isfinite(*position) || !(width > 0.0) || span <= 0 ||
        !(std::abs(deck.rate) <= ipc::kMaxDeckRate) || !(sample_rate > 0.0)) {
        return std::nullopt;
    }
    const double rate = std::max(std::abs(deck.rate), kMinDrawnRate);
    return RowScale{.at = std::clamp(*position, -kFarthest, kFarthest),
                    .pixels_per_frame = width / (span * rate * sample_rate)};
}

TrackWaveform make_waveform(const analysis::Analysis& analysis, std::uint32_t sample_rate) {
    TrackWaveform waveform{.sample_rate = sample_rate,
                           .frames = analysis.frames,
                           .frames_per_point = analysis.waveform.frames_per_point,
                           .grid = std::nullopt,
                           .points = {},
                           .levels = {}};
    if (analysis.grid) {
        waveform.grid = analysis::fold(*analysis.grid, analysis::kDefaultBpmRange);
    }
    const std::span<const ipc::WaveformPoint> found{analysis.waveform.points};
    if (found.empty()) {
        return waveform;
    }
    // All the levels have less than twice the points, and one for each level
    // that rounds up.
    waveform.points.reserve((2 * found.size()) + std::numeric_limits<std::size_t>::digits);
    waveform.points.assign(found.begin(), found.end());
    waveform.levels.push_back({.first = 0, .points = found.size()});
    while (waveform.levels.back().points > 1) {
        const Level above = waveform.levels.back();
        const std::size_t end = above.first + above.points;
        for (std::size_t n = above.first; n < end; n += 2) {
            const ipc::WaveformPoint left = waveform.points[n];
            waveform.points.push_back(n + 1 < end ? higher(left, waveform.points[n + 1]) : left);
        }
        waveform.levels.push_back({.first = end, .points = waveform.points.size() - end});
    }
    return waveform;
}

bool fits(const TrackWaveform& waveform, const client::DeckInfo& deck) noexcept {
    return waveform.sample_rate == deck.track_sample_rate &&
           (!deck.complete || waveform.frames == deck.frames_ready);
}

int Zoom::span() const noexcept {
    return std::span{kSpans}[index_];
}

void Zoom::in() noexcept {
    index_ -= index_ > 0 ? 1U : 0U;
}

void Zoom::out() noexcept {
    index_ += index_ + 1 < kSpans.size() ? 1U : 0U;
}

RowView row_view(const client::DeckInfo& deck, std::optional<double> position,
                 const TrackWaveform* waveform, int span, double width) noexcept {
    const std::optional<RowScale> scale = row_scale(deck, position, span, width);
    if (!scale) {
        return {};
    }
    const auto [at, pixels_per_frame] = *scale;
    const double middle = width / 2.0;
    const double left = at - (middle / pixels_per_frame);

    RowView view;
    view.empty = false;
    view.start = middle - (at * pixels_per_frame);
    view.end = middle + ((track_length(deck) - at) * pixels_per_frame);
    if (waveform == nullptr) {
        return view;
    }
    view.end = middle + ((static_cast<double>(waveform->frames) - at) * pixels_per_frame);

    if (!waveform->levels.empty() && waveform->frames_per_point > 0) {
        double frames_per_point = waveform->frames_per_point;
        std::size_t level = 0;
        while (level + 1 < waveform->levels.size() &&
               1.0 / (pixels_per_frame * frames_per_point) > kMaxPointsPerPixel) {
            frames_per_point *= 2.0;
            ++level;
        }
        view.level = level;
        view.points_per_pixel = 1.0 / (pixels_per_frame * frames_per_point);
        view.first_point = left / frames_per_point;
    }
    if (waveform->grid && waveform->grid->bpm > 0.0) {
        const double beat =
            60.0 / waveform->grid->bpm * static_cast<double>(deck.track_sample_rate);
        if (beat * pixels_per_frame >= kMinLineSpacing) {
            const double first = waveform->grid->first_beat;
            // The first line that isn't left of the row, nor before the first
            // beat.
            const double n = std::max(0.0, std::ceil((left - first) / beat));
            view.first_line = (first + (n * beat) - left) * pixels_per_frame;
            view.line_spacing = beat * pixels_per_frame;
        }
    }
    return view;
}

std::string tempo_text(const TrackWaveform* waveform, double rate) {
    if (waveform == nullptr || !waveform->grid || !(std::abs(rate) <= ipc::kMaxDeckRate)) {
        return {};
    }
    return std::format("{:.1f}", waveform->grid->bpm * std::abs(rate));
}

} // namespace ks::ui_model
