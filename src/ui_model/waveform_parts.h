// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// What a deck's row and its overview have in common. Defined in waveform.cpp.

#include <ks/client/snapshot.h>
#include <ks/ipc/analysis_segment.h>

#include <optional>

namespace ks::ui_model {

/// The higher of `a` and `b`, band by band.
[[nodiscard]] ipc::WaveformPoint higher(ipc::WaveformPoint a, ipc::WaveformPoint b) noexcept;

/// The deck's length, in frames: what has been decoded once that has ended, and
/// the estimate until then. Infinite without one, as in deck_text().
[[nodiscard]] double track_length(const client::DeckInfo& deck) noexcept;

/// How a row turns frames into pixels.
struct RowScale {
    /// The track frame at the playhead, which is at half the row's width.
    double at = 0.0;
    double pixels_per_frame = 0.0;
};

/// The scale of `deck`'s row, with track frame `position` at the playhead and
/// `span` seconds across `width` pixels. Nothing if the row is empty.
[[nodiscard]] std::optional<RowScale> row_scale(const client::DeckInfo& deck,
                                                std::optional<double> position, int span,
                                                double width) noexcept;

} // namespace ks::ui_model
