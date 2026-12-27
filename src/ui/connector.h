// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// Private to ks::ui: the thread that owns the session with kool_spin
/// (specs/ui-process/spec.md requirements 15 to 17, 20, and 21).

#include <ks/client/controls.h>
#include <ks/client/session.h>
#include <ks/ipc/messages.h>

#include <QObject>
#include <QSocketNotifier>
#include <QString>
#include <QTimer>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <utility>

namespace ks::ui {

/// Connects to kool_spin, keeps connecting until it can, and passes on what
/// comes. Lives on a thread of its own, where it may wait: every function is
/// called through a queued connection, and every signal is received through one.
class Connector : public QObject {
    Q_OBJECT

public:
    explicit Connector(std::filesystem::path runtime_dir) : runtime_dir_{std::move(runtime_dir)} {}

    /// Tries to connect, now and every second until it has.
    void connect_now();
    /// Asks for `path` on deck `deck`, from 0. load_ended() follows, unless
    /// the connection is lost first.
    void load(quint32 deck, const QString& path);
    /// Asks kool_spin to stop. stopped() follows, unless the connection is lost
    /// first.
    void stop_session();
    /// Answers what pinged(), show_asked(), and stop_asked() passed on.
    void answer_ping(quint32 id);
    void answer_show(quint32 id);
    /// stopped() follows.
    void answer_stop(quint32 id);

Q_SIGNALS:
    /// It has a session, as its UI. `controls` is the receiver's from then on.
    void connected(std::shared_ptr<ks::client::Controls> controls);
    /// The session has gone.
    void lost();
    /// kool_spin has another UI.
    void refused(const QString& why);
    void files_changed(const ks::ipc::msg::DeckFiles& files);
    void load_ended(quint32 deck, const QString& error);
    void pinged(quint32 id);
    void show_asked(quint32 id, const QString& token);
    void stop_asked(quint32 id);
    void stopped();
    void warned(const QString& line);

private:
    /// Connects, attaches, and takes a ring. Nothing if there's no session.
    std::optional<client::Session> attach();
    /// Passes on every event there is.
    void drain();
    void handle(const ipc::Message& message);
    /// The session is over: says so, and tries again in a second.
    void lose();

    std::filesystem::path runtime_dir_;
    std::optional<client::Session> session_;
    std::unique_ptr<QSocketNotifier> notifier_;
    std::unique_ptr<QTimer> retry_;
    /// The loads asked for, by request ID, and their decks.
    std::map<std::uint32_t, quint32> loads_;
    std::optional<std::uint32_t> stop_;
};

} // namespace ks::ui
