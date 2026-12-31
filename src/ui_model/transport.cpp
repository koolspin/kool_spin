// SPDX-License-Identifier: GPL-3.0-or-later
#include <ks/ui_model/transport.h>

#include <ks/client/command.h>
#include <ks/client/snapshot.h>
#include <ks/ui_model/session_line.h>

#include <cmath>
#include <cstdint>

namespace ks::ui_model {

Transport::Transport(std::uint32_t deck) noexcept : deck_{deck} {}

void Transport::update(const client::DeckInfo& deck, std::uint64_t read, Clock::time_point now) {
    state_ = deck;
    if (hold_ && (!deck.loaded || deck.track_id != hold_->track_id)) {
        hold_.reset();
    }
    playing_.update(read, now);
    position_.update(read, now);
    cue_.update(read, now);
    tempo_.update(read, now);
}

void Transport::sent(std::uint64_t sequence, Clock::time_point now) noexcept {
    if (asked_.ends_hold) {
        hold_.reset();
    }
    if (asked_.hold) {
        hold_ = asked_.hold;
    }
    if (asked_.playing) {
        playing_.sent(*asked_.playing, sequence, now);
    }
    if (asked_.position) {
        position_.sent(*asked_.position, sequence, now);
    }
    if (asked_.cue) {
        cue_.sent(*asked_.cue, sequence, now);
    }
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
    hold_.reset();
    bend_.reset();
    asked_ = {};
    playing_.forget();
    position_.forget();
    cue_.forget();
    tempo_.forget();
}

Commands Transport::press_cue() {
    asked_ = {};
    if (!state_.loaded) {
        return {};
    }
    const bool preview = !playing() && at_cue();
    asked_.hold = Hold{.track_id = state_.track_id, .preview = preview};
    if (playing()) {
        return go_back();
    }
    if (preview) {
        asked_.playing = true;
        return {client::set_playing(deck_, true)};
    }
    asked_.cue = position();
    return {client::set_cue_point(deck_, position())};
}

Commands Transport::release_cue() {
    asked_ = {};
    return end_cue();
}

Commands Transport::press_play() {
    asked_ = {};
    if (!state_.loaded) {
        return {};
    }
    // A deck that plays only because CUE is held plays on.
    const bool play = previewing() || !playing();
    asked_.ends_hold = true;
    asked_.playing = play;
    return {client::set_playing(deck_, play)};
}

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

Commands Transport::seek_to(double frame) {
    asked_ = {};
    if (!state_.loaded) {
        return {};
    }
    asked_.position = frame;
    return {client::seek(deck_, frame)};
}

Commands Transport::release_all() {
    asked_ = {};
    Commands commands = end_cue();
    for (const client::Command& command : end_nudge()) {
        commands.push_back(command);
    }
    return commands;
}

Commands Transport::end_cue() {
    const bool back = previewing();
    hold_.reset();
    return back ? go_back() : Commands{};
}

Commands Transport::go_back() {
    asked_.playing = false;
    asked_.position = cue();
    return {client::set_playing(deck_, false), client::seek(deck_, cue())};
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

client::DeckInfo Transport::state() const noexcept {
    client::DeckInfo state = state_;
    if (state.loaded) {
        state.playing = playing();
        state.position = position();
        state.cue = cue();
    }
    return state;
}

client::DeckInfo Transport::in_row(client::DeckInfo published) const noexcept {
    // What's unread is for the track of the last whole state.
    if (published.loaded && state_.loaded && published.track_id == state_.track_id) {
        published.cue = cue_.value().value_or(published.cue);
        if (!published.playing) {
            published.position = position_.value().value_or(published.position);
        }
    }
    return published;
}

double Transport::tempo() const noexcept {
    return bend_ ? bend_->tempo : tempo_.value().value_or(state_.rate);
}

bool Transport::cue_lit() const noexcept {
    return state_.loaded && (hold_ || (!playing() && at_cue()));
}

bool Transport::play_lit() const noexcept {
    return state_.loaded && playing() && !previewing();
}

bool Transport::playing() const noexcept {
    return playing_.value().value_or(state_.playing);
}

double Transport::position() const noexcept {
    return position_.value().value_or(state_.position);
}

double Transport::cue() const noexcept {
    return cue_.value().value_or(state_.cue);
}

bool Transport::at_cue() const noexcept {
    return std::abs(position() - cue()) <= kAtCue;
}

bool Transport::previewing() const noexcept {
    return hold_ && hold_->preview;
}

} // namespace ks::ui_model
