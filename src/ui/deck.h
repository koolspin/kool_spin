// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// Private to ks::ui: one deck, as the window shows it and works it
/// (specs/ui-process/spec.md requirement 23, specs/deck-views/spec.md). On the
/// main thread.

#include <ks/client/snapshot.h>
#include <ks/ui_model/decks.h>
#include <ks/ui_model/seeker.h>
#include <ks/ui_model/session_line.h>
#include <ks/ui_model/transport.h>
#include <ks/ui_model/waveform.h>

#include "slider_value.h"
#include <QtQmlIntegration/qqmlintegration.h>

#include <QObject>
#include <QString>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace ks::ui {

class Sender;

class Deck : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("the Backend has them")

    Q_PROPERTY(QString name READ name NOTIFY changed)
    Q_PROPERTY(QString state READ state NOTIFY changed)
    Q_PROPERTY(QString position READ position NOTIFY changed)
    Q_PROPERTY(QString time_left READ time_left NOTIFY changed)
    Q_PROPERTY(QString length READ length NOTIFY changed)
    Q_PROPERTY(QString rate READ rate NOTIFY changed)
    Q_PROPERTY(QString tempo READ tempo NOTIFY changed)
    Q_PROPERTY(QString waveform READ waveform NOTIFY changed)
    Q_PROPERTY(bool cue_lit READ cue_lit NOTIFY changed)
    Q_PROPERTY(bool play_lit READ play_lit NOTIFY changed)
    Q_PROPERTY(bool can_load READ can_load NOTIFY changed)
    Q_PROPERTY(bool can_play READ can_play NOTIFY changed)
    Q_PROPERTY(ks::ui::SliderValue* tempo_slider READ tempo_slider CONSTANT)
    /// Whether the cue point is in the deck's row, and the place of its middle
    /// there. Set with the row, once per frame.
    Q_PROPERTY(bool has_row_cue READ has_row_cue NOTIFY row_cue_changed)
    Q_PROPERTY(double row_cue_x READ row_cue_x NOTIFY row_cue_changed)

public:
    /// Deck `index`, from 0. It sends through `sender`, which must outlive it.
    Deck(std::uint32_t index, Sender& sender, QObject* parent);

    [[nodiscard]] QString name() const { return QString::fromStdString(text_.name); }
    [[nodiscard]] QString state() const { return QString::fromStdString(text_.state); }
    [[nodiscard]] QString position() const { return QString::fromStdString(text_.position); }
    [[nodiscard]] QString time_left() const { return QString::fromStdString(time_left_); }
    [[nodiscard]] QString length() const { return QString::fromStdString(text_.length); }
    [[nodiscard]] QString rate() const { return QString::fromStdString(text_.rate); }
    /// As it plays; empty if it isn't known.
    [[nodiscard]] QString tempo() const { return tempo_; }
    /// Why there's no waveform; empty if there is one, or no track.
    [[nodiscard]] QString waveform() const { return waveform_; }
    /// Both as the engine says, or as a button has asked until the engine has
    /// read it.
    [[nodiscard]] bool cue_lit() const noexcept { return cue_lit_; }
    [[nodiscard]] bool play_lit() const noexcept { return play_lit_; }
    [[nodiscard]] bool can_load() const noexcept { return can_load_; }
    /// There's a track, and an engine that takes commands.
    [[nodiscard]] bool can_play() const noexcept { return can_play_; }
    /// The rate without a nudge.
    [[nodiscard]] SliderValue* tempo_slider() const noexcept { return tempo_slider_; }
    [[nodiscard]] bool has_row_cue() const noexcept { return row_cue_.has_value(); }
    [[nodiscard]] double row_cue_x() const noexcept { return row_cue_.value_or(0.0); }

    /// PLAY goes down.
    Q_INVOKABLE void press_play();
    /// CUE goes down, and is let go.
    Q_INVOKABLE void press_cue();
    Q_INVOKABLE void release_cue();
    /// A nudge goes down, a bigger one if `fast`, and is let go.
    Q_INVOKABLE void press_slower(bool fast);
    Q_INVOKABLE void release_slower();
    Q_INVOKABLE void press_faster(bool fast);
    Q_INVOKABLE void release_faster();

    // What the hand does in the overview, `width` wide, and in the row: see
    // ui_model::Seeker.
    Q_INVOKABLE void grab_overview(double x, double width);
    Q_INVOKABLE void move_overview(double x, double width);
    Q_INVOKABLE void let_go_overview();
    Q_INVOKABLE void grab_row();
    Q_INVOKABLE void drag_row(double pixels, int span, double width);
    Q_INVOKABLE void let_go_row();
    /// The window took the hand away from either.
    Q_INVOKABLE void cancel_seek();

    /// The deck's state, and the last sequence number that the engine has read
    /// from our ring, both from a state that was read whole at `now`.
    void follow(const client::DeckInfo& deck, std::uint64_t read, ui_model::Clock::time_point now);
    /// Sends what its slider and its row have waiting, one command for each. Once
    /// per frame, after follow().
    void send_waiting();
    /// Nothing can be sent any more: nothing is held, and nothing is awaited.
    void lose() noexcept;
    /// Another session: forgets the last one's state too.
    void start_over() noexcept;

    /// What it shows, from now on.
    void update(ui_model::DeckText text, std::string time_left, bool can_load, bool can_play);
    void update_waveform(const QString& tempo, const QString& waveform);
    /// After follow(), or a command: the track, and its waveform, or null.
    void update_track(const std::shared_ptr<const ui_model::TrackWaveform>& waveform);

    /// See ui_model::Transport::in_row().
    [[nodiscard]] client::DeckInfo in_row(const client::DeckInfo& published) const noexcept {
        return transport_.in_row(published);
    }
    /// Where the cue point is in the row, if it's there.
    void update_row_cue(std::optional<double> x);

    /// For the overview, as update_track() left them: the deck as the engine
    /// published it, but as it was asked to be until the engine has read that, and
    /// where the hand is while it holds the overview.
    [[nodiscard]] const client::DeckInfo& track() const noexcept { return track_; }
    [[nodiscard]] const std::shared_ptr<const ui_model::TrackWaveform>&
    track_waveform() const noexcept {
        return track_waveform_;
    }

Q_SIGNALS:
    void changed();
    /// track() or track_waveform() has, as in every frame while the deck plays.
    void track_changed();
    void row_cue_changed();
    /// A button has been worked, which the window doesn't show yet.
    void worked();

private:
    /// Sends the transport's `commands`, which `what` the deck.
    void press(const ui_model::Commands& commands, std::string_view what);
    void send_tempo();
    /// Sends the row's last movement. Before a button's commands too, which
    /// otherwise wouldn't know of it.
    void send_row();

    std::uint32_t index_;
    Sender* sender_;
    ui_model::Transport transport_;
    ui_model::Seeker seeker_;
    /// A child of this, which deletes it.
    SliderValue* tempo_slider_;

    ui_model::DeckText text_{.name = "empty",
                             .state = {},
                             .position = {},
                             .length = {},
                             .rate = {},
                             .loaded = false,
                             .playing = false};
    std::string time_left_;
    QString tempo_;
    QString waveform_;
    client::DeckInfo track_;
    std::shared_ptr<const ui_model::TrackWaveform> track_waveform_;
    std::optional<double> row_cue_;
    bool cue_lit_ = false;
    bool play_lit_ = false;
    bool can_load_ = false;
    bool can_play_ = false;
};

} // namespace ks::ui
