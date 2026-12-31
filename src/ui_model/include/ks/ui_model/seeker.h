// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// Seeking by hand, in a deck's overview and in its row
/// (specs/deck-views/spec.md requirements 9 and 10).

#include <ks/client/snapshot.h>

#include <cstdint>
#include <optional>

namespace ks::ui_model {

/// One deck's two holds. `deck` is always Transport::state(), so that a PLAY or
/// a seek that the engine hasn't read yet counts.
class Seeker {
public:
    /// Once per frame, before to_send(), and after a button's commands have been
    /// sent. Another track, or none, ends both holds for good, and playing ends
    /// the row's.
    void update(const client::DeckInfo& deck) noexcept;

    /// The hand takes the overview, `width` wide, at `x`, and moves to another.
    /// Nothing is sought until it lets go. Doesn't start without a known length.
    void grab_overview(const client::DeckInfo& deck, double x, double width) noexcept;
    void move_overview(double x, double width) noexcept;
    /// The track frame under the hand, within what has been decoded: where the
    /// position line is meanwhile. Nothing if the overview isn't held.
    [[nodiscard]] std::optional<double>
    overview_target(const client::DeckInfo& deck) const noexcept;
    /// Where to seek, once.
    [[nodiscard]] std::optional<double> let_go_overview(const client::DeckInfo& deck) noexcept;

    /// The hand takes the row. Doesn't start on a deck that plays, or an empty
    /// one.
    void grab_row(const client::DeckInfo& deck) noexcept;
    /// It's now `pixels` to the right of where it took the row, which is `width`
    /// pixels wide with `span` seconds.
    void drag_row(const client::DeckInfo& deck, double pixels, int span, double width) noexcept;
    /// What's still to be sent stays so.
    void let_go_row() noexcept;
    /// The track frame to seek to with this frame, if the row has moved since the
    /// last one that was sent. The same again until sent() is called.
    [[nodiscard]] std::optional<double> to_send() const noexcept;
    void sent() noexcept;

    /// The window took the hand away: the row is let go, and the overview too,
    /// but without seeking.
    void cancel() noexcept;
    /// There's no ring any more: nothing is held, and nothing is sent.
    void lose() noexcept;

private:
    struct OverviewHold {
        std::uint64_t track_id = 0;
        double x = 0.0;
        double width = 0.0;
    };
    struct RowHold {
        /// The track frame at the playhead when the hand was at `from_pixels`.
        double from = 0.0;
        double from_pixels = 0.0;
        /// The last movement, and the scale that it had.
        double pixels = 0.0;
        int span = 0;
        double width = 0.0;
        double rate = 0.0;
        /// Where the last movement has put the track.
        double target = 0.0;
    };

    std::optional<OverviewHold> overview_;
    std::optional<RowHold> row_;
    /// Outlives row_: the last movement may still have to be sent.
    std::optional<double> unsent_;
    /// The track that the row's hold, or unsent_, belongs to.
    std::uint64_t row_track_ = 0;
};

} // namespace ks::ui_model
