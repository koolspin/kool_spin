// SPDX-License-Identifier: GPL-3.0-or-later

#include "mixer.h"

#include <ks/client/command.h>
#include <ks/client/snapshot.h>
#include <ks/ipc/state.h>
#include <ks/ui_model/controls.h>
#include <ks/ui_model/session_line.h>

#include "sender.h"
#include "slider_value.h"

#include <QList>
#include <QObject>
#include <cstdint>
#include <format>
#include <memory>
#include <optional>
#include <utility>

namespace ks::ui {

namespace {

// What a new mixer has (specs/mixer/spec.md).
constexpr double kFullFader = 1.0;
constexpr double kUnchangedDb = 0.0;
constexpr double kCueOnly = 0.0;
constexpr double kCentre = 0.5;

/// A slider that `parent` deletes.
SliderValue* make_slider(ui_model::Slider slider, double unknown, QObject* parent) {
    return std::make_unique<SliderValue>(slider, unknown, parent).release();
}

/// Sends what `slider` has waiting, as the command that `make` makes of it.
template <typename Make>
void send_slider(Sender& sender, SliderValue& slider, Make make) {
    if (const std::optional<double> value = slider.to_send()) {
        sender.send(make(*value),
                    [&slider](std::uint64_t sequence, ui_model::Clock::time_point now) {
                        slider.sent(sequence, now);
                    });
    }
}

/// One that shows `value`, as if the engine had said it.
template <typename Value>
ui_model::Switch<Value> fresh(Value value) noexcept {
    ui_model::Switch<Value> made;
    made.update(value, 0, {});
    return made;
}

} // namespace

Channel::Channel(std::uint32_t index, Sender& sender, QObject* parent)
    : QObject{parent}, index_{index}, sender_{&sender},
      fader_{make_slider(ui_model::Slider::Fader, kFullFader, this)},
      trim_{make_slider(ui_model::Slider::Trim, kUnchangedDb, this)}, side_{fresh(Side::Thru)} {}

void Channel::press_phones() {
    if (!can_work_) {
        return;
    }
    const bool on = !phones_.value();
    sender_->press({client::set_channel_cue(index_, on)},
                   std::format("switch the headphones of deck {}", index_ + 1),
                   [this, on](std::uint64_t sequence, ui_model::Clock::time_point now) {
                       phones_.sent(on, sequence, now);
                   });
    Q_EMIT worked();
}

void Channel::press_side(Side side) {
    if (!can_work_) {
        return;
    }
    sender_->press({client::set_crossfader_assign(index_, std::to_underlying(side))},
                   std::format("change the crossfader's side of deck {}", index_ + 1),
                   [this, side](std::uint64_t sequence, ui_model::Clock::time_point now) {
                       side_.sent(side, sequence, now);
                   });
    Q_EMIT worked();
}

void Channel::follow(const client::ChannelInfo& channel, std::uint64_t read,
                     ui_model::Clock::time_point now) {
    fader_->follow(channel.fader, read, now);
    trim_->follow(channel.trim_db, read, now);
    phones_.update(channel.cue, read, now);
    side_.update(static_cast<Side>(channel.side), read, now);
}

void Channel::send_waiting() {
    send_slider(*sender_, *fader_,
                [this](double position) { return client::set_fader(index_, position); });
    send_slider(*sender_, *trim_, [this](double db) { return client::set_trim(index_, db); });
}

void Channel::lose() noexcept {
    fader_->lose();
    trim_->lose();
    phones_.lose();
    side_.lose();
}

void Channel::start_over() noexcept {
    fader_->start_over();
    trim_->start_over();
    phones_ = {};
    side_ = fresh(Side::Thru);
}

void Channel::update(bool can_work) {
    fader_->show();
    trim_->show();
    if (phones_.value() == shown_phones_ && side_.value() == shown_side_ && can_work == can_work_) {
        return;
    }
    shown_phones_ = phones_.value();
    shown_side_ = side_.value();
    can_work_ = can_work;
    Q_EMIT changed();
}

Mixer::Mixer(Sender& sender, QObject* parent)
    : QObject{parent}, sender_{&sender},
      main_level_{make_slider(ui_model::Slider::MainLevel, kUnchangedDb, this)},
      headphone_level_{make_slider(ui_model::Slider::HeadphoneLevel, kUnchangedDb, this)},
      cue_mix_{make_slider(ui_model::Slider::CueMix, kCueOnly, this)},
      crossfader_{make_slider(ui_model::Slider::Crossfader, kCentre, this)} {
    for (std::uint32_t i = 0; i < ipc::kStateDecks; ++i) {
        channels_.append(std::make_unique<Channel>(i, sender, this).release());
        QObject::connect(channels_.constLast(), &Channel::worked, this, &Mixer::worked);
    }
}

void Mixer::follow(const client::Snapshot& snapshot, std::uint64_t read,
                   ui_model::Clock::time_point now) {
    qsizetype index = 0;
    for (const client::ChannelInfo& channel : snapshot.channels) {
        channels_[index]->follow(channel, read, now);
        ++index;
    }
    main_level_->follow(snapshot.mixer.main_level_db, read, now);
    headphone_level_->follow(snapshot.mixer.headphone_level_db, read, now);
    cue_mix_->follow(snapshot.mixer.cue_mix, read, now);
    crossfader_->follow(snapshot.mixer.crossfader, read, now);
}

void Mixer::send_waiting() {
    for (Channel* const channel : std::as_const(channels_)) {
        channel->send_waiting();
    }
    send_slider(*sender_, *main_level_, client::set_main_level);
    send_slider(*sender_, *headphone_level_, client::set_headphone_level);
    send_slider(*sender_, *cue_mix_, client::set_cue_mix);
    send_slider(*sender_, *crossfader_, client::set_crossfader);
}

void Mixer::lose() noexcept {
    for (Channel* const channel : std::as_const(channels_)) {
        channel->lose();
    }
    for (SliderValue* const slider : {main_level_, headphone_level_, cue_mix_, crossfader_}) {
        slider->lose();
    }
}

void Mixer::start_over() noexcept {
    for (Channel* const channel : std::as_const(channels_)) {
        channel->start_over();
    }
    for (SliderValue* const slider : {main_level_, headphone_level_, cue_mix_, crossfader_}) {
        slider->start_over();
    }
}

void Mixer::update(bool can_work) {
    for (Channel* const channel : std::as_const(channels_)) {
        channel->update(can_work);
    }
    for (SliderValue* const slider : {main_level_, headphone_level_, cue_mix_, crossfader_}) {
        slider->show();
    }
    if (can_work != can_work_) {
        can_work_ = can_work;
        Q_EMIT changed();
    }
}

} // namespace ks::ui
