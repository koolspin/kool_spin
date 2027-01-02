// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// Private to ks::ui: what the QML shows and calls (specs/ui-process/spec.md
/// requirements 20 to 27). It runs on the main thread, and never waits.

#include <ks/client/controls.h>
#include <ks/client/snapshot.h>
#include <ks/ipc/messages.h>
#include <ks/ipc/state.h>
#include <ks/ui/window.h>
#include <ks/ui_model/controls.h>
#include <ks/ui_model/decks.h>
#include <ks/ui_model/frame_stats.h>
#include <ks/ui_model/playhead.h>
#include <ks/ui_model/session_line.h>
#include <ks/ui_model/waveform.h>

#include "deck.h"
#include "level_meter.h"
#include "mixer.h"
#include "sender.h"
#include "waveforms.h"
#include <QtQmlIntegration/qqmlintegration.h>

#include <QEvent>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QQuickWindow>
#include <QString>
#include <QThread>
#include <QTimer>
#include <array>
#include <chrono>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <map>
#include <memory>

namespace ks::ui {

class Analyst;
class Connector;
class Waveforms;

class Backend : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

    /// start() has been called: the window follows a session.
    Q_PROPERTY(bool active READ active NOTIFY active_changed)
    Q_PROPERTY(QString session_line READ session_line NOTIFY changed)
    Q_PROPERTY(QString output READ output NOTIFY changed)
    /// Why the waveforms can't be drawn; empty if they can.
    Q_PROPERTY(QString waveforms_text READ waveforms_text NOTIFY changed)
    /// All of them, shown or not.
    Q_PROPERTY(QList<ks::ui::Deck*> decks READ decks CONSTANT)
    Q_PROPERTY(ks::ui::Mixer* mixer READ mixer CONSTANT)
    Q_PROPERTY(ks::ui::LevelMeter* main_meter READ main_meter CONSTANT)
    /// How many decks are shown, from the first one: 2 or 4.
    Q_PROPERTY(int decks_shown READ decks_shown NOTIFY decks_shown_changed)
    /// False while deck 3 or 4 plays.
    Q_PROPERTY(bool can_show_two READ can_show_two NOTIFY decks_shown_changed)

public:
    explicit Backend(QObject* parent = nullptr);
    Backend(const Backend&) = delete;
    Backend& operator=(const Backend&) = delete;
    Backend(Backend&&) = delete;
    Backend& operator=(Backend&&) = delete;
    /// Ends the sessions' threads.
    ~Backend() override;

    /// See connect_window().
    void start(QQuickWindow& window, const std::filesystem::path& runtime_dir, WindowEvents events,
               WindowOptions options);

    /// What start() does without its threads: shows whatever session on_connected()
    /// and the other handlers below are told of (MadeUpSession).
    void follow(QQuickWindow& window, WindowEvents events, WindowOptions options);

    [[nodiscard]] bool active() const noexcept { return window_ != nullptr; }
    [[nodiscard]] QString session_line() const { return session_line_; }
    [[nodiscard]] QString output() const { return output_; }
    [[nodiscard]] QString waveforms_text() const { return waveforms_text_; }
    [[nodiscard]] QList<Deck*> decks() const { return decks_; }
    [[nodiscard]] Mixer* mixer() const noexcept { return mixer_; }
    [[nodiscard]] LevelMeter* main_meter() const noexcept { return main_meter_; }
    [[nodiscard]] int decks_shown() const noexcept { return decks_shown_.count(); }
    [[nodiscard]] bool can_show_two() const noexcept { return decks_shown_.can_show_two(); }

    /// Reads the engine's state, and shows it.
    void refresh();
    /// The same, sends what the sliders and the rows have waiting, and moves the
    /// waveforms on. Once per frame.
    Q_INVOKABLE void draw_frame(ks::ui::Waveforms* waveforms);
    Q_INVOKABLE void load(int deck, const QString& path);
    /// Shows `count` decks, 2 or 4, unless it can't.
    Q_INVOKABLE void show_decks(int count);
    /// The user wants the window closed. True if they must be asked first;
    /// otherwise it's on its way.
    Q_INVOKABLE bool close();
    /// They've said yes.
    Q_INVOKABLE void close_confirmed();

    /// Sees the window go out of sight, for the frame statistics.
    bool eventFilter(QObject* watched, QEvent* event) override;

    // What the session's threads say.
    void on_connected(const std::shared_ptr<client::Controls>& controls);
    void on_lost();
    void on_files(const ipc::msg::DeckFiles& files);
    void on_waveform(quint64 track_id,
                     const std::shared_ptr<const ui_model::TrackWaveform>& waveform);
    void on_no_waveform(quint64 track_id, const QString& why);

Q_SIGNALS:
    void active_changed();
    void changed();
    void decks_shown_changed();

private:
    void on_load_ended(quint32 deck, const QString& error);
    void on_show(quint32 id, const QString& token);

    [[nodiscard]] ui_model::CloseDecision decide() const;
    void close_as(ui_model::Closing closing);
    /// Has the analyst, if there is one, analyze the tracks on the decks.
    void analyze_files();
    /// Says finished, once.
    void finish();
    /// refresh(), and sends what the sliders and the rows have waiting. Once per
    /// frame, or now and then while none is drawn.
    void work();
    /// What refresh() does, and if `send`, work().
    void refresh_and(bool send);
    /// Reads the engine's state, and tells whatever waits for the engine's
    /// answer. Sends nothing.
    void read_state();
    /// There's a ring, and an engine that reads it.
    [[nodiscard]] bool can_send(ui_model::Clock::time_point now) const;
    /// Shows the state that was read last. A button that this disables while it's
    /// held is let go, which must be shown too: that waits until the first is done.
    void show();
    void show_once();
    /// From now on, which decks are shown is as `next` says.
    void set_decks_shown(const ui_model::DecksShown& next);
    /// Shows why the waveforms can't be drawn, and logs it.
    void cannot_draw(const QString& why);
    /// Forgets the waveforms of tracks that are on no deck.
    void forget_waveforms();
    /// How often the window's display refreshes; 0 if that isn't known.
    [[nodiscard]] std::chrono::nanoseconds refresh_interval() const;
    /// Counts a frame that reached the display at `when`.
    void count_frame(ui_model::HostClock::time_point when);
    /// The waveform of the track on `deck`, or why there's none.
    [[nodiscard]] std::expected<std::shared_ptr<const ui_model::TrackWaveform>, QString>
    waveform_of(const client::DeckInfo& deck) const;
    void log(const std::string& line) const;

    QPointer<QQuickWindow> window_;
    WindowEvents events_;
    bool closing_ = false;
    bool finished_ = false;
    /// In show(), and whether something has changed meanwhile.
    bool showing_ = false;
    bool show_again_ = false;

    WindowOptions options_;

    QThread thread_;
    /// Lives on thread_, and is deleted there. Null without a connection of the
    /// window's own (follow()), as is analyst_.
    Connector* connector_ = nullptr;

    QThread analysis_thread_;
    /// Lives on analysis_thread_, and is deleted there.
    Analyst* analyst_ = nullptr;

    std::shared_ptr<client::Controls> controls_;
    client::Snapshot snapshot_;
    ui_model::TrackFiles files_;
    ui_model::SessionLine line_;
    Sender sender_{line_};
    /// The tracks on the decks, as kool_spin last said.
    ipc::msg::DeckFiles on_decks_;
    /// By track ID: the tracks that have been analyzed, or can't be. One stays
    /// while kool_spin or the engine has it on a deck.
    std::map<std::uint64_t, std::expected<std::shared_ptr<const ui_model::TrackWaveform>, QString>>
        waveforms_;
    ui_model::FrameClock frame_clock_;
    std::array<ui_model::Playhead, ipc::kStateDecks> playheads_;
    ui_model::FrameStats frame_stats_;
    /// Whether it's known how Qt draws the window.
    bool has_graphics_ = false;
    /// For the log's first lines: the files have come, and so has all of the
    /// state, and they've been written.
    bool has_files_ = false;
    bool has_state_ = false;
    bool logged_ = false;

    QString session_line_;
    QString output_;
    QString waveforms_text_;
    QList<Deck*> decks_;
    /// Children of this, which deletes them.
    Mixer* mixer_;
    LevelMeter* main_meter_;
    ui_model::DecksShown decks_shown_;
    /// Whether each deck has a load in flight.
    QList<bool> loading_;
    /// Reads the state while no frame is drawn.
    QTimer idle_;
    ui_model::Clock::time_point refreshed_;
};

} // namespace ks::ui
