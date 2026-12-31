// SPDX-License-Identifier: GPL-3.0-or-later

#include <ks/ui_model/overview.h>

#include <ks/client/snapshot.h>
#include <ks/ipc/analysis_segment.h>
#include <ks/ui_model/text.h>
#include <ks/ui_model/waveform.h>

#include "tenths.h"
#include "waveform_parts.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace ks::ui_model {

namespace {

/// The length of `deck`'s track, in frames, if there's an overview of it.
std::optional<double> overview_length(const client::DeckInfo& deck) noexcept {
    const double length = track_length(deck);
    if (!deck.loaded || !std::isfinite(length) || !(length > 0.0)) {
        return std::nullopt;
    }
    return length;
}

} // namespace

std::vector<ipc::WaveformPoint> overview_columns(const TrackWaveform& waveform, int width) {
    if (width < 1 || waveform.levels.empty() || waveform.frames == 0 ||
        waveform.frames_per_point == 0) {
        return {};
    }
    const std::uint64_t frames = waveform.frames;
    const auto columns = static_cast<std::uint64_t>(width);

    // The coarsest level whose points are at most a column wide. The next one's
    // are wider, so a column has fewer than two of this one's in it. In whole
    // numbers, times `columns`, so that rounding can't lose a peak: a track has
    // at most 2^28 frames.
    std::uint64_t point = std::uint64_t{waveform.frames_per_point} * columns;
    std::size_t level = 0;
    while (level + 1 < waveform.levels.size() && 2 * point <= frames) {
        point *= 2;
        ++level;
    }
    const Level chosen = waveform.levels[level];
    const std::span<const ipc::WaveformPoint> points =
        std::span{waveform.points}.subspan(chosen.first, chosen.points);

    std::vector<ipc::WaveformPoint> found;
    found.reserve(static_cast<std::size_t>(columns));
    for (std::uint64_t column = 0; column < columns; ++column) {
        // Every point that the column touches.
        const std::uint64_t first = column * frames / point;
        const std::uint64_t last = (((column + 1) * frames) - 1) / point;
        ipc::WaveformPoint highest;
        for (std::uint64_t n = first; n <= last && n < points.size(); ++n) {
            highest = higher(highest, points[static_cast<std::size_t>(n)]);
        }
        found.push_back(highest);
    }
    return found;
}

std::optional<double> overview_x(const client::DeckInfo& deck, double frame,
                                 double width) noexcept {
    const std::optional<double> length = overview_length(deck);
    if (!length || !std::isfinite(frame) || !(width > 0.0)) {
        return std::nullopt;
    }
    return std::clamp(frame, 0.0, *length) * width / *length;
}

std::optional<double> overview_frame(const client::DeckInfo& deck, double x,
                                     double width) noexcept {
    const std::optional<double> length = overview_length(deck);
    if (!length || !std::isfinite(x) || !(width > 0.0)) {
        return std::nullopt;
    }
    return std::min(std::clamp(x, 0.0, width) * *length / width,
                    static_cast<double>(deck.frames_ready));
}

std::optional<double> dragged_frame(const client::DeckInfo& deck, double from, double pixels,
                                    int span, double width) noexcept {
    const std::optional<RowScale> scale = row_scale(deck, from, span, width);
    if (!scale || !deck.loaded || deck.playing || !std::isfinite(pixels)) {
        return std::nullopt;
    }
    // To the right is towards the track's start.
    return std::clamp(scale->at - (pixels / scale->pixels_per_frame), 0.0,
                      static_cast<double>(deck.frames_ready));
}

std::optional<double> cue_x(const client::DeckInfo& deck, std::optional<double> position, int span,
                            double width) noexcept {
    const std::optional<RowScale> scale = row_scale(deck, position, span, width);
    if (!scale || !deck.loaded) {
        return std::nullopt;
    }
    const double x = (width / 2.0) + ((deck.cue - scale->at) * scale->pixels_per_frame);
    const bool inside = x >= 0.0 && x <= width; // Not NaN.
    return inside ? std::optional{x} : std::nullopt;
}

std::string time_left_text(const client::DeckInfo& deck) {
    if (!deck.loaded) {
        return {};
    }
    // As deck_text() has them, so that the three add up: infinite or NaN, which
    // isn't shown, without a sample rate.
    const auto sample_rate = static_cast<double>(deck.track_sample_rate);
    const std::optional<std::uint64_t> length = shown_tenths(track_length(deck) / sample_rate);
    const std::optional<std::uint64_t> played = shown_tenths(deck.position / sample_rate);
    if (!length || !played) {
        return std::string{kNoTime};
    }
    return "-" + tenths_text(*length - std::min(*played, *length));
}

} // namespace ks::ui_model
