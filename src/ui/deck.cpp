// SPDX-License-Identifier: GPL-3.0-or-later

#include "deck.h"

#include <ks/client/snapshot.h>
#include <ks/ui_model/decks.h>
#include <ks/ui_model/session_line.h>
#include <ks/ui_model/transport.h>

#include "sender.h"

#include <QObject>
#include <QString>
#include <cstdint>
#include <format>
#include <string>
#include <string_view>
#include <utility>

namespace ks::ui {

Deck::Deck(std::uint32_t index, Sender& sender, QObject* parent)
    : QObject{parent}, index_{index}, sender_{&sender}, transport_{index} {}

void Deck::press_play() {
    if (can_play_) {
        press(transport_.press_play(), "play or pause");
    }
}

void Deck::press_cue() {
    if (can_play_) {
        press(transport_.press_cue(), "cue");
    }
}

// What has been held is let go whatever the deck can do now: a nudge outlives
// its track. The transport knows whether there's anything to send.
void Deck::release_cue() {
    press(transport_.release_cue(), "cue");
}

void Deck::press_slower(bool fast) {
    if (can_play_) {
        press(transport_.press_nudge(ui_model::Nudge::Slower, fast), "nudge");
    }
}

void Deck::release_slower() {
    press(transport_.release_nudge(ui_model::Nudge::Slower), "nudge");
}

void Deck::press_faster(bool fast) {
    if (can_play_) {
        press(transport_.press_nudge(ui_model::Nudge::Faster, fast), "nudge");
    }
}

void Deck::release_faster() {
    press(transport_.release_nudge(ui_model::Nudge::Faster), "nudge");
}

void Deck::press(const ui_model::Commands& commands, std::string_view what) {
    sender_->press(commands, std::format("{} deck {}", what, index_ + 1),
                   [this](std::uint64_t sequence, ui_model::Clock::time_point now) {
                       transport_.sent(sequence, now);
                   });
    Q_EMIT worked();
}

void Deck::follow(const client::DeckInfo& deck, std::uint64_t read,
                  ui_model::Clock::time_point now) {
    transport_.update(deck, read, now);
}

void Deck::lose() noexcept {
    transport_.lose();
}

void Deck::start_over() noexcept {
    transport_ = ui_model::Transport{index_};
}

void Deck::update(ui_model::DeckText text, std::string time_left, bool can_load, bool can_play) {
    const bool cue_lit = transport_.cue_lit();
    const bool play_lit = transport_.play_lit();
    if (text == text_ && time_left == time_left_ && cue_lit == cue_lit_ && play_lit == play_lit_ &&
        can_load == can_load_ && can_play == can_play_) {
        return;
    }
    text_ = std::move(text);
    time_left_ = std::move(time_left);
    cue_lit_ = cue_lit;
    play_lit_ = play_lit;
    can_load_ = can_load;
    can_play_ = can_play;
    Q_EMIT changed();
}

void Deck::update_waveform(const QString& tempo, const QString& waveform) {
    if (tempo != tempo_ || waveform != waveform_) {
        tempo_ = tempo;
        waveform_ = waveform;
        Q_EMIT changed();
    }
}

} // namespace ks::ui
