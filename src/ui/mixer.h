// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// Private to ks::ui: the mixer, as the window shows it and works it
/// (specs/deck-views/spec.md requirements 19 to 25). On the main thread. None of
/// it needs a track.

#include <ks/client/command.h>
#include <ks/client/snapshot.h>
#include <ks/ui_model/controls.h>
#include <ks/ui_model/session_line.h>

#include "slider_value.h"
#include <QtQmlIntegration/qqmlintegration.h>

#include <QList>
#include <QObject>
#include <QtTypes>
#include <cstdint>

namespace ks::ui {

class Sender;

/// One deck's channel.
class Channel : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("the Mixer has them")

    Q_PROPERTY(ks::ui::SliderValue* fader READ fader CONSTANT)
    Q_PROPERTY(ks::ui::SliderValue* trim READ trim CONSTANT)
    Q_PROPERTY(bool phones READ phones NOTIFY changed)
    Q_PROPERTY(ks::ui::Channel::Side side READ side NOTIFY changed)
    Q_PROPERTY(bool can_work READ can_work NOTIFY changed)

public:
    /// The crossfader's. Qt's code generators don't know std::uint8_t.
    enum class Side : quint8 {
        A = static_cast<quint8>(client::Side::A),
        B = static_cast<quint8>(client::Side::B),
        Thru = static_cast<quint8>(client::Side::Thru),
    };
    Q_ENUM(Side)

    /// Channel `index`, from 0. It sends through `sender`, which must outlive it.
    Channel(std::uint32_t index, Sender& sender, QObject* parent);

    [[nodiscard]] SliderValue* fader() const noexcept { return fader_; }
    [[nodiscard]] SliderValue* trim() const noexcept { return trim_; }
    /// Both as the engine says, or as a button has asked until the engine has
    /// read it.
    [[nodiscard]] bool phones() const noexcept { return shown_phones_; }
    [[nodiscard]] Side side() const noexcept { return shown_side_; }
    /// There's an engine that takes commands.
    [[nodiscard]] bool can_work() const noexcept { return can_work_; }

    /// PHONES goes down: on if it was off, and off if it was on.
    Q_INVOKABLE void press_phones();
    /// The button of a side goes down.
    Q_INVOKABLE void press_side(ks::ui::Channel::Side side);

    // These are as for a Deck.

    void follow(const client::ChannelInfo& channel, std::uint64_t read,
                ui_model::Clock::time_point now);
    void send_waiting();
    void lose() noexcept;
    void start_over() noexcept;
    void update(bool can_work);

Q_SIGNALS:
    void changed();
    /// A button has been worked, which the window doesn't show yet.
    void worked();

private:
    std::uint32_t index_;
    Sender* sender_;
    /// Children of this, which deletes them.
    SliderValue* fader_;
    SliderValue* trim_;
    ui_model::Switch<bool> phones_;
    ui_model::Switch<Side> side_;

    bool shown_phones_ = false;
    Side shown_side_ = Side::Thru;
    bool can_work_ = false;
};

/// The channels, and the controls between the panels.
class Mixer : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("the Backend has it")

    /// One for each deck, shown or not.
    Q_PROPERTY(QList<ks::ui::Channel*> channels READ channels CONSTANT)
    Q_PROPERTY(ks::ui::SliderValue* main_level READ main_level CONSTANT)
    Q_PROPERTY(ks::ui::SliderValue* headphone_level READ headphone_level CONSTANT)
    /// In the headphones: from the cued channels alone to the main mix alone.
    Q_PROPERTY(ks::ui::SliderValue* cue_mix READ cue_mix CONSTANT)
    Q_PROPERTY(ks::ui::SliderValue* crossfader READ crossfader CONSTANT)
    Q_PROPERTY(bool can_work READ can_work NOTIFY changed)

public:
    /// It sends through `sender`, which must outlive it.
    Mixer(Sender& sender, QObject* parent);

    [[nodiscard]] QList<Channel*> channels() const { return channels_; }
    [[nodiscard]] SliderValue* main_level() const noexcept { return main_level_; }
    [[nodiscard]] SliderValue* headphone_level() const noexcept { return headphone_level_; }
    [[nodiscard]] SliderValue* cue_mix() const noexcept { return cue_mix_; }
    [[nodiscard]] SliderValue* crossfader() const noexcept { return crossfader_; }
    /// There's an engine that takes commands.
    [[nodiscard]] bool can_work() const noexcept { return can_work_; }

    // These are as for a Deck, and pass it on to the channels.

    void follow(const client::Snapshot& snapshot, std::uint64_t read,
                ui_model::Clock::time_point now);
    void send_waiting();
    void lose() noexcept;
    void start_over() noexcept;
    void update(bool can_work);

Q_SIGNALS:
    void changed();
    /// A channel's button has been worked, which the window doesn't show yet.
    void worked();

private:
    Sender* sender_;
    /// Children of this, which deletes them.
    QList<Channel*> channels_;
    SliderValue* main_level_;
    SliderValue* headphone_level_;
    SliderValue* cue_mix_;
    SliderValue* crossfader_;
    bool can_work_ = false;
};

} // namespace ks::ui
