// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// The whole track in a deck's panel, and seeking in it and in the deck's row
/// (specs/deck-views/spec.md requirements 6, 7, and 9 to 11).

#include <ks/client/snapshot.h>
#include <ks/ipc/analysis_segment.h>
#include <ks/ui_model/waveform.h>

#include <optional>
#include <string>
#include <vector>

namespace ks::ui_model {

/// `waveform` as `width` columns, from the track's start to its end, each with
/// at least the highest value, band by band, of the points in it, and at most
/// that of its neighbours too.
/// Its work depends on `width`, not on the track. Empty without points, or for
/// a width below 1.
[[nodiscard]] std::vector<ipc::WaveformPoint> overview_columns(const TrackWaveform& waveform,
                                                               int width);

/// Where track frame `frame` of `deck` is in an overview `width` wide: from 0 to
/// `width`. Nothing for an empty deck, one whose length isn't known, or a frame
/// that isn't finite.
[[nodiscard]] std::optional<double> overview_x(const client::DeckInfo& deck, double frame,
                                               double width) noexcept;
/// The track frame at `x`, which can be outside the overview: within the track,
/// and what has been decoded of it. Nothing as overview_x().
[[nodiscard]] std::optional<double> overview_frame(const client::DeckInfo& deck, double x,
                                                   double width) noexcept;

/// The track frame at the playhead once `deck`'s row, `width` pixels wide with
/// `span` seconds, has been dragged by `pixels` to the right with `from` there:
/// within what has been decoded. Nothing on a deck that plays, or an empty one.
[[nodiscard]] std::optional<double> dragged_frame(const client::DeckInfo& deck, double from,
                                                  double pixels, int span, double width) noexcept;

/// Where `deck`'s cue point is in its row, in pixels from the left edge, with
/// track frame `position` at the playhead: as row_view() has its places. Nothing
/// if it's outside the row, or row_view() would be empty.
[[nodiscard]] std::optional<double> cue_x(const client::DeckInfo& deck,
                                          std::optional<double> position, int span,
                                          double width) noexcept;

/// The time left, as time_text() with a minus: `-3:12.4`. The time played and
/// the time left add up to the length, as shown. Empty for an empty deck, and
/// `-:--.-` if the length isn't known.
[[nodiscard]] std::string time_left_text(const client::DeckInfo& deck);

} // namespace ks::ui_model
