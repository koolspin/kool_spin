// SPDX-License-Identifier: GPL-3.0-or-later
// CUE and PLAY are stubs: specs/deck-views/plan.md has them written.

#include <ks/ui_model/transport.h>

#include <ks/client/command.h>
#include <ks/client/snapshot.h>
#include <ks/ui_model/session_line.h>

#include <cstdint>

namespace ks::ui_model {

Transport::Transport(std::uint32_t deck) noexcept : deck_{deck} {}

void Transport::update(const client::DeckInfo& deck, std::uint64_t read, Clock::time_point now) {
    state_ = deck;
    tempo_.update(read, now);
}

void Transport::sent(std::uint64_t sequence, Clock::time_point now) noexcept {
    if (asked_.bend) {
        bend_ = asked_.bend;
        // The nudge's own tempo counts from now on.
        tempo_.forget();
    }
    if (asked_.tempo) {
        tempo_.sent(*asked_.tempo, sequence, now);
    }
    asked_ = {};
}

void Transport::lose() noexcept {
    bend_.reset();
    asked_ = {};
    tempo_.forget();
}

// NOLINTBEGIN(readability-convert-member-functions-to-static): stubs
Commands Transport::press_cue() {
    return {};
}
Commands Transport::release_cue() {
    return {};
}
Commands Transport::press_play() {
    return {};
}
// NOLINTEND(readability-convert-member-functions-to-static)

Commands Transport::press_nudge(Nudge nudge, bool fast) {
    asked_ = {};
    if (!state_.loaded) {
        return {};
    }
    const double by = fast ? kFastNudge : kNudge;
    // From the tempo, not from the rate, which another nudge may be bending.
    const Bend bend{
        .nudge = nudge, .factor = nudge == Nudge::Faster ? 1.0 + by : 1.0 - by, .tempo = tempo()};
    asked_.bend = bend;
    return {client::set_rate(deck_, bend.tempo * bend.factor)};
}

Commands Transport::release_nudge(Nudge nudge) {
    asked_ = {};
    return bend_ && bend_->nudge == nudge ? end_nudge() : Commands{};
}

Commands Transport::set_tempo(double rate) {
    asked_ = {};
    if (!state_.loaded) {
        return {};
    }
    if (!bend_) {
        asked_.tempo = rate;
        return {client::set_rate(deck_, rate)};
    }
    Bend bend = *bend_;
    bend.tempo = rate;
    asked_.bend = bend;
    return {client::set_rate(deck_, bend.tempo * bend.factor)};
}

Commands Transport::release_all() {
    asked_ = {};
    return end_nudge();
}

Commands Transport::end_nudge() {
    if (!bend_) {
        return {};
    }
    // Exactly what it was: dividing the rate by the factor would only be near it.
    const double tempo = bend_->tempo;
    bend_.reset();
    asked_.tempo = tempo;
    return {client::set_rate(deck_, tempo)};
}

double Transport::tempo() const noexcept {
    return bend_ ? bend_->tempo : tempo_.value().value_or(state_.rate);
}

// NOLINTBEGIN(readability-convert-member-functions-to-static): stubs
bool Transport::cue_lit() const noexcept {
    return false;
}
bool Transport::play_lit() const noexcept {
    return false;
}
// NOLINTEND(readability-convert-member-functions-to-static)

} // namespace ks::ui_model
