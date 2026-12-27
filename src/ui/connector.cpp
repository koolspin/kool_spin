// SPDX-License-Identifier: GPL-3.0-or-later

#include "connector.h"

#include <ks/client/controls.h>
#include <ks/client/session.h>
#include <ks/ipc/messages.h>

#include <QObject>
#include <QSocketNotifier>
#include <QString>
#include <QTimer>
#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <tuple>
#include <utility>
#include <variant>

namespace ks::ui {

namespace {

namespace msg = ipc::msg;

/// How often it tries to connect (requirement 15).
constexpr std::chrono::seconds kRetry{1};
/// How long kool_spin has to answer while it connects.
constexpr client::Milliseconds kAnswer{5'000};

} // namespace

void Connector::connect_now() {
    if (!retry_) {
        // Made here, so that it runs on this thread.
        retry_ = std::make_unique<QTimer>();
        retry_->setSingleShot(true);
        QObject::connect(retry_.get(), &QTimer::timeout, this, &Connector::connect_now);
    }
    if (session_) {
        return;
    }
    session_ = attach();
    if (!session_) {
        retry_->start(kRetry);
        return;
    }
    notifier_ = std::make_unique<QSocketNotifier>(session_->socket(), QSocketNotifier::Read);
    QObject::connect(notifier_.get(), &QSocketNotifier::activated, this, &Connector::drain);
    // Events may have come with the answers.
    drain();
}

std::optional<client::Session> Connector::attach() {
    client::Result<client::Session> session =
        client::Session::connect("ks-ui", runtime_dir_, kAnswer);
    if (!session) {
        return std::nullopt;
    }
    const client::Result<std::uint32_t> id = session->start_attach_ui();
    if (!id) {
        return std::nullopt;
    }
    // Nothing else is sent to a client before it's the UI.
    const client::Result<ipc::Message> answer = session->next_event(kAnswer);
    if (!answer) {
        return std::nullopt;
    }
    if (const auto* const error = std::get_if<msg::Error>(&answer->body)) {
        if (error->code == ipc::ErrorCode::Refused) {
            Q_EMIT refused(QString::fromStdString(error->text));
        }
        return std::nullopt;
    }
    if (const client::Result<std::uint32_t> ring = session->open_ring(kAnswer);
        !ring && session->connected()) {
        Q_EMIT warned(QString::fromStdString("no command ring: " + ring.error().text));
    }
    client::Result<client::Controls> controls = session->take_controls();
    if (!controls || !session->start_watch_decks()) {
        return std::nullopt;
    }
    Q_EMIT connected(std::make_shared<client::Controls>(std::move(*controls)));
    return std::move(*session);
}

void Connector::drain() {
    while (session_) {
        const client::Result<ipc::Message> event = session_->next_event();
        if (event) {
            handle(*event);
        } else if (event.error().kind == client::ErrorKind::Timeout) {
            return;
        } else {
            lose();
        }
    }
}

void Connector::handle(const ipc::Message& message) {
    const std::uint32_t id = message.request_id;
    if (const auto* const files = std::get_if<msg::DeckFiles>(&message.body)) {
        Q_EMIT files_changed(*files);
    } else if (std::holds_alternative<msg::Ping>(message.body)) {
        Q_EMIT pinged(id);
    } else if (const auto* const show = std::get_if<msg::ShowUi>(&message.body)) {
        Q_EMIT show_asked(id, QString::fromStdString(show->token));
    } else if (std::holds_alternative<msg::Stop>(message.body)) {
        Q_EMIT stop_asked(id);
    } else if (const auto found = loads_.find(id); found != loads_.end()) {
        const quint32 deck = found->second;
        loads_.erase(found);
        const auto* const error = std::get_if<msg::Error>(&message.body);
        Q_EMIT load_ended(deck, error == nullptr ? QString{} : QString::fromStdString(error->text));
    } else if (stop_ == id) {
        stop_.reset();
        Q_EMIT stopped();
    }
}

void Connector::lose() {
    notifier_.reset();
    session_.reset();
    loads_.clear();
    stop_.reset();
    Q_EMIT lost();
    retry_->start(kRetry);
}

void Connector::load(quint32 deck, const QString& path) {
    if (!session_) {
        return;
    }
    if (const client::Result<std::uint32_t> id = session_->start_load(deck, path.toStdString())) {
        loads_.emplace(*id, deck);
    } else if (session_->connected()) {
        Q_EMIT load_ended(deck, QString::fromStdString(id.error().text));
    }
    drain();
}

void Connector::stop_session() {
    if (!session_) {
        return;
    }
    if (const client::Result<std::uint32_t> id = session_->start_stop()) {
        stop_ = *id;
    }
    drain();
}

void Connector::answer_ping(quint32 id) {
    // A failure shows as the connection's end, in drain().
    if (session_) {
        std::ignore = session_->answer_ping(id);
    }
}

void Connector::answer_show(quint32 id) {
    if (session_) {
        std::ignore = session_->answer_show(id);
    }
}

void Connector::answer_stop(quint32 id) {
    if (session_) {
        std::ignore = session_->answer_stop(id);
    }
    Q_EMIT stopped();
}

} // namespace ks::ui
