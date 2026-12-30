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
#include <ks/ui_model/decks.h>
#include <ks/ui_model/frame_stats.h>
#include <ks/ui_model/playhead.h>
#include <ks/ui_model/session_line.h>
#include <ks/ui_model/waveform.h>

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

/// One deck, as the window shows it.
class Deck : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("the Backend has them")

    Q_PROPERTY(QString name READ name NOTIFY changed)
    Q_PROPERTY(QString state READ state NOTIFY changed)
    Q_PROPERTY(QString position READ position NOTIFY changed)
    Q_PROPERTY(QString length READ length NOTIFY changed)
    Q_PROPERTY(QString rate READ rate NOTIFY changed)
    Q_PROPERTY(QString tempo READ tempo NOTIFY changed)
    Q_PROPERTY(QString waveform READ waveform NOTIFY changed)
    Q_PROPERTY(bool playing READ playing NOTIFY changed)
    Q_PROPERTY(bool can_load READ can_load NOTIFY changed)
    Q_PROPERTY(bool can_play READ can_play NOTIFY changed)

public:
    using QObject::QObject;

    [[nodiscard]] QString name() const { return QString::fromStdString(text_.name); }
    [[nodiscard]] QString state() const { return QString::fromStdString(text_.state); }
    [[nodiscard]] QString position() const { return QString::fromStdString(text_.position); }
    [[nodiscard]] QString length() const { return QString::fromStdString(text_.length); }
    [[nodiscard]] QString rate() const { return QString::fromStdString(text_.rate); }
    /// As it plays; empty if it isn't known.
    [[nodiscard]] QString tempo() const { return tempo_; }
    /// Why there's no waveform; empty if there is one, or no track.
    [[nodiscard]] QString waveform() const { return waveform_; }
    [[nodiscard]] bool playing() const noexcept { return text_.playing; }
    [[nodiscard]] bool can_load() const noexcept { return can_load_; }
    [[nodiscard]] bool can_play() const noexcept { return can_play_; }

    void update(ui_model::DeckText text, bool can_load, bool can_play);
    void update_waveform(const QString& tempo, const QString& waveform);

Q_SIGNALS:
    void changed();

private:
    ui_model::DeckText text_{.name = "empty",
                             .state = {},
                             .position = {},
                             .length = {},
                             .rate = {},
                             .loaded = false,
                             .playing = false};
    QString tempo_;
    QString waveform_;
    bool can_load_ = false;
    bool can_play_ = false;
};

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
    Q_PROPERTY(QList<ks::ui::Deck*> decks READ decks CONSTANT)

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

    /// Reads the engine's state, and shows it.
    void refresh();
    /// The same, and moves the waveforms on. Once per frame.
    Q_INVOKABLE void draw_frame(ks::ui::Waveforms* waveforms);
    Q_INVOKABLE void load(int deck, const QString& path);
    Q_INVOKABLE void play_or_pause(int deck);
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

private:
    void on_load_ended(quint32 deck, const QString& error);
    void on_show(quint32 id, const QString& token);

    [[nodiscard]] ui_model::CloseDecision decide() const;
    void close_as(ui_model::Closing closing);
    /// Has the analyst, if there is one, analyze the tracks on the decks.
    void analyze_files();
    /// Says finished, once.
    void finish();
    void show();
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
    /// Whether each deck has a load in flight.
    QList<bool> loading_;
    /// Reads the state while no frame is drawn.
    QTimer idle_;
    ui_model::Clock::time_point refreshed_;
};

} // namespace ks::ui
