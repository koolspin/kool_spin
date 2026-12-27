// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// Private to ks::ui: what the QML shows and calls (specs/ui-process/spec.md
/// requirements 20 to 27). It runs on the main thread, and never waits.

#include <ks/client/controls.h>
#include <ks/client/snapshot.h>
#include <ks/ipc/messages.h>
#include <ks/ui/window.h>
#include <ks/ui_model/decks.h>
#include <ks/ui_model/session_line.h>

#include <QtQmlIntegration/qqmlintegration.h>

#include <QList>
#include <QObject>
#include <QPointer>
#include <QQuickWindow>
#include <QString>
#include <QThread>
#include <QTimer>
#include <filesystem>
#include <memory>

namespace ks::ui {

class Connector;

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
    [[nodiscard]] bool playing() const noexcept { return text_.playing; }
    [[nodiscard]] bool can_load() const noexcept { return can_load_; }
    [[nodiscard]] bool can_play() const noexcept { return can_play_; }

    void update(ui_model::DeckText text, bool can_load, bool can_play);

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
    Q_PROPERTY(QList<ks::ui::Deck*> decks READ decks CONSTANT)

public:
    explicit Backend(QObject* parent = nullptr);
    Backend(const Backend&) = delete;
    Backend& operator=(const Backend&) = delete;
    Backend(Backend&&) = delete;
    Backend& operator=(Backend&&) = delete;
    /// Ends the session's thread.
    ~Backend() override;

    /// See connect_window().
    void start(QQuickWindow& window, const std::filesystem::path& runtime_dir, WindowEvents events);

    [[nodiscard]] bool active() const noexcept { return window_ != nullptr; }
    [[nodiscard]] QString session_line() const { return session_line_; }
    [[nodiscard]] QString output() const { return output_; }
    [[nodiscard]] QList<Deck*> decks() const { return decks_; }

    /// Reads the engine's state, and shows it. Once per frame.
    Q_INVOKABLE void refresh();
    Q_INVOKABLE void load(int deck, const QString& path);
    Q_INVOKABLE void play_or_pause(int deck);
    /// The user wants the window closed. True if they must be asked first;
    /// otherwise it's on its way.
    Q_INVOKABLE bool close();
    /// They've said yes.
    Q_INVOKABLE void close_confirmed();

Q_SIGNALS:
    void active_changed();
    void changed();

private:
    void on_connected(const std::shared_ptr<client::Controls>& controls);
    void on_lost();
    void on_files(const ipc::msg::DeckFiles& files);
    void on_load_ended(quint32 deck, const QString& error);
    void on_show(quint32 id, const QString& token);

    [[nodiscard]] ui_model::CloseDecision decide() const;
    void close_as(ui_model::Closing closing);
    /// Says finished, once.
    void finish();
    void show();
    void log(const std::string& line) const;

    QPointer<QQuickWindow> window_;
    WindowEvents events_;
    bool closing_ = false;
    bool finished_ = false;

    QThread thread_;
    /// Lives on thread_, and is deleted there.
    Connector* connector_ = nullptr;

    std::shared_ptr<client::Controls> controls_;
    client::Snapshot snapshot_;
    ui_model::TrackFiles files_;
    ui_model::SessionLine line_;
    /// For the log's first lines: the files have come, and so has all of the
    /// state, and they've been written.
    bool has_files_ = false;
    bool has_state_ = false;
    bool logged_ = false;

    QString session_line_;
    QString output_;
    QList<Deck*> decks_;
    /// Whether each deck has a load in flight.
    QList<bool> loading_;
    /// Reads the state while no frame is drawn.
    QTimer idle_;
    ui_model::Clock::time_point refreshed_;
};

} // namespace ks::ui
