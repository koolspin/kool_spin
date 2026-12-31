// SPDX-License-Identifier: GPL-3.0-or-later

#include "deck.h"

#include <ks/client/command.h>
#include <ks/client/snapshot.h>
#include <ks/ui_model/controls.h>
#include <ks/ui_model/decks.h>
#include <ks/ui_model/seeker.h>
#include <ks/ui_model/session_line.h>
#include <ks/ui_model/transport.h>
#include <ks/ui_model/waveform.h>

#include "sender.h"
#include "slider_value.h"

#include <QObject>
#include <QString>
#include <cstdint>
#include <format>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace ks::ui {

namespace {

/// The rate of a track that plays as it was recorded.
constexpr double kOwnSpeed = 1.0;

} // namespace

Deck::Deck(std::uint32_t index, Sender& sender, QObject* parent)
    : QObject{parent}, index_{index}, sender_{&sender}, transport_{index},
      tempo_slider_{
          std::make_unique<SliderValue>(ui_model::Slider::Tempo, kOwnSpeed, this).release()} {}

void Deck::press_play() {
    if (can_play_) {
        send_row();
        press(transport_.press_play(), "play or pause");
    }
}

void Deck::press_cue() {
    if (can_play_) {
        send_row();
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

void Deck::grab_overview(double x, double width) {
    if (can_play_) {
        seeker_.grab_overview(transport_.state(), x, width);
    }
}

void Deck::move_overview(double x, double width) {
    seeker_.move_overview(x, width);
}

void Deck::let_go_overview() {
    if (const std::optional<double> target = seeker_.let_go_overview(transport_.state())) {
        // So that the row's doesn't come after it.
        send_row();
        press(transport_.seek_to(*target), "seek");
    }
}

void Deck::grab_row() {
    if (can_play_) {
        seeker_.grab_row(transport_.state());
    }
}

void Deck::drag_row(double pixels, int span, double width) {
    seeker_.drag_row(transport_.state(), pixels, span, width);
}

void Deck::let_go_row() {
    seeker_.let_go_row();
}

void Deck::cancel_seek() {
    seeker_.cancel();
}

void Deck::press(const ui_model::Commands& commands, std::string_view what) {
    sender_->press(commands, std::format("{} deck {}", what, index_ + 1),
                   [this](std::uint64_t sequence, ui_model::Clock::time_point now) {
                       transport_.sent(sequence, now);
                   });
    // A deck that plays now has its row let go.
    seeker_.update(transport_.state());
    Q_EMIT worked();
}

void Deck::follow(const client::DeckInfo& deck, std::uint64_t read,
                  ui_model::Clock::time_point now) {
    transport_.update(deck, read, now);
    seeker_.update(transport_.state());
    tempo_slider_->follow(transport_.tempo(), read, now);
}

void Deck::send_waiting() {
    send_row();
    send_tempo();
}

void Deck::send_row() {
    const std::optional<double> target = seeker_.to_send();
    if (!target) {
        return;
    }
    // None on an empty deck, for which the seeker has nothing either.
    for (const client::Command& command : transport_.seek_to(*target)) {
        sender_->send(command, [this](std::uint64_t sequence, ui_model::Clock::time_point now) {
            transport_.sent(sequence, now);
            seeker_.sent();
        });
    }
}

void Deck::send_tempo() {
    const std::optional<double> rate = tempo_slider_->to_send();
    if (!rate) {
        return;
    }
    const ui_model::Commands commands = transport_.set_tempo(*rate);
    if (commands.empty()) {
        // The deck has emptied: there's nothing left to ask for.
        tempo_slider_->lose();
        return;
    }
    sender_->send(commands.front(),
                  [this](std::uint64_t sequence, ui_model::Clock::time_point now) {
                      transport_.sent(sequence, now);
                      tempo_slider_->sent(sequence, now);
                  });
}

void Deck::lose() noexcept {
    transport_.lose();
    seeker_.lose();
    tempo_slider_->lose();
}

void Deck::start_over() noexcept {
    transport_ = ui_model::Transport{index_};
    seeker_.lose();
    tempo_slider_->start_over();
}

void Deck::update(ui_model::DeckText text, std::string time_left, bool can_load, bool can_play) {
    tempo_slider_->show();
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

void Deck::update_track(const std::shared_ptr<const ui_model::TrackWaveform>& waveform) {
    client::DeckInfo track = transport_.state();
    track.position = seeker_.overview_target(track).value_or(track.position);
    if (track != track_ || waveform != track_waveform_) {
        track_ = track;
        track_waveform_ = waveform;
        Q_EMIT track_changed();
    }
}

void Deck::update_row_cue(std::optional<double> x) {
    if (x != row_cue_) {
        row_cue_ = x;
        Q_EMIT row_cue_changed();
    }
}

} // namespace ks::ui
