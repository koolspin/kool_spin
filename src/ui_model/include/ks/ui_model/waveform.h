// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// What the waveform area shows for each deck (specs/waveforms/spec.md
/// requirements 10 to 18 and 20): a track's waveform, ready to draw at any
/// zoom, and where it goes in its row.

#include <ks/analysis/grid.h>
#include <ks/analysis/results.h>
#include <ks/client/snapshot.h>
#include <ks/ipc/analysis_segment.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace ks::ui_model {

/// A copy of a waveform, at half the resolution of the one before it.
struct Level {
    /// Where it starts in TrackWaveform::points.
    std::size_t first = 0;
    std::size_t points = 0;

    friend bool operator==(const Level&, const Level&) = default;
};

/// A track's waveform and grid. The renderer uploads one once, and tells it
/// from another by its address.
struct TrackWaveform {
    std::uint32_t sample_rate = 0;
    /// The track's length.
    std::uint64_t frames = 0;
    /// The frames in a point of the first level.
    std::uint32_t frames_per_point = 0;
    /// Folded into kDefaultBpmRange.
    std::optional<analysis::Grid> grid;
    /// Every level, one after another.
    std::vector<ipc::WaveformPoint> points;
    /// The analysis's own points, and then copies down to a single point, each
    /// of whose points has the highest value, band by band, of two of the one
    /// before. None without points.
    std::vector<Level> levels;
};

/// `analysis`, of a track at `sample_rate`, ready to draw.
[[nodiscard]] TrackWaveform make_waveform(const analysis::Analysis& analysis,
                                          std::uint32_t sample_rate);

/// Whether `waveform` is of the track that `deck` has (requirement 10).
[[nodiscard]] bool fits(const TrackWaveform& waveform, const client::DeckInfo& deck) noexcept;

/// The spans, in seconds across the area, and which one is used at first.
inline constexpr std::array<int, 6> kSpans{2, 4, 8, 16, 32, 64};
inline constexpr std::size_t kFirstSpan = 2;

/// Grid lines closer than this, in pixels, are left out.
inline constexpr double kMinLineSpacing = 8.0;

/// A deck that plays slower than this, either way, is drawn at this rate's scale.
inline constexpr double kMinDrawnRate = 0.1;

/// The zoom, for all rows (requirement 18).
class Zoom {
public:
    [[nodiscard]] int span() const noexcept;
    /// Shows less time, or more; at the last span, does nothing.
    void in() noexcept;
    void out() noexcept;

private:
    std::size_t index_ = kFirstSpan;
};

/// Where things are in a row, in pixels from its left edge, the playhead being
/// at half its width.
struct RowView {
    /// Nothing is drawn but the background and the playhead.
    bool empty = true;

    /// The track's start and its end; the end is infinite while the length
    /// isn't known. Either can be far outside the row.
    double start = 0.0;
    double end = 0.0;

    /// Which of the waveform's levels to draw. Nothing without a waveform.
    std::optional<std::size_t> level;
    /// The level's point at the left edge, with a fraction: point n is n to
    /// n + 1. Can be negative.
    double first_point = 0.0;
    /// At most 2.
    double points_per_pixel = 0.0;

    /// A grid line at or after the left edge, and the distance to the next; 0
    /// without lines. They're drawn from `start` to `end` only.
    double first_line = 0.0;
    double line_spacing = 0.0;

    friend bool operator==(const RowView&, const RowView&) = default;
};

/// The row of `deck`, with track frame `position` at the playhead (nothing: an
/// empty row), `span` seconds across `width` pixels. `waveform` is null while
/// there's none, and must fit the deck otherwise.
[[nodiscard]] RowView row_view(const client::DeckInfo& deck, std::optional<double> position,
                               const TrackWaveform* waveform, int span, double width) noexcept;

/// `waveform`'s tempo at `rate`, with one decimal, such as `126.0`. Empty
/// without a waveform, a grid, or a rate that a deck can have.
[[nodiscard]] std::string tempo_text(const TrackWaveform* waveform, double rate);

/// What a row says in place of a waveform.
inline constexpr const char* kAnalyzing = "Analyzing\u2026";
inline constexpr const char* kChangedFile = "No waveform: the file has changed since it was loaded";
inline constexpr const char* kNoGraphics = "No graphics driver: the waveforms can't be drawn";

} // namespace ks::ui_model
