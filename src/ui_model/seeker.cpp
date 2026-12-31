// SPDX-License-Identifier: GPL-3.0-or-later

#include <ks/ui_model/seeker.h>

#include <ks/client/snapshot.h>
#include <ks/ui_model/overview.h>

#include <optional>

namespace ks::ui_model {

void Seeker::update(const client::DeckInfo& deck) noexcept {
    if (overview_ && (!deck.loaded || deck.track_id != overview_->track_id)) {
        overview_.reset();
    }
    if (!deck.loaded || deck.playing || deck.track_id != row_track_) {
        row_.reset();
        unsent_.reset();
    }
}

void Seeker::grab_overview(const client::DeckInfo& deck, double x, double width) noexcept {
    overview_.reset();
    if (overview_frame(deck, x, width)) {
        overview_ = OverviewHold{.track_id = deck.track_id, .x = x, .width = width};
    }
}

void Seeker::move_overview(double x, double width) noexcept {
    if (overview_) {
        overview_->x = x;
        overview_->width = width;
    }
}

std::optional<double> Seeker::overview_target(const client::DeckInfo& deck) const noexcept {
    if (!overview_ || deck.track_id != overview_->track_id) {
        return std::nullopt;
    }
    return overview_frame(deck, overview_->x, overview_->width);
}

std::optional<double> Seeker::let_go_overview(const client::DeckInfo& deck) noexcept {
    const std::optional<double> target = overview_target(deck);
    overview_.reset();
    return target;
}

void Seeker::grab_row(const client::DeckInfo& deck) noexcept {
    // What an earlier hold still has to send counts, if it's for this track.
    update(deck);
    row_.reset();
    if (deck.loaded && !deck.playing) {
        const double from = unsent_.value_or(deck.position);
        row_ = RowHold{.from = from, .target = from};
        row_track_ = deck.track_id;
    }
}

void Seeker::drag_row(const client::DeckInfo& deck, double pixels, int span,
                      double width) noexcept {
    update(deck);
    if (!row_) {
        return;
    }
    if (span != row_->span || width != row_->width || deck.rate != row_->rate) {
        // The distance so far had another scale: the wheel has zoomed, or the
        // tempo has changed.
        row_->from = row_->target;
        row_->from_pixels = row_->pixels;
        row_->span = span;
        row_->width = width;
        row_->rate = deck.rate;
    }
    const std::optional<double> target =
        dragged_frame(deck, row_->from, pixels - row_->from_pixels, span, width);
    if (!target) {
        return;
    }
    row_->pixels = pixels;
    if (*target != row_->target) {
        row_->target = *target;
        unsent_ = target;
    }
}

void Seeker::let_go_row() noexcept {
    row_.reset();
}

std::optional<double> Seeker::to_send() const noexcept {
    return unsent_;
}

void Seeker::sent() noexcept {
    unsent_.reset();
}

void Seeker::cancel() noexcept {
    overview_.reset();
    row_.reset();
}

void Seeker::lose() noexcept {
    cancel();
    unsent_.reset();
}

} // namespace ks::ui_model
