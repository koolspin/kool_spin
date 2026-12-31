// SPDX-License-Identifier: GPL-3.0-or-later

#include <ks/ui/window.h>

#include <ks/client/controls.h>
#include <ks/ipc/messages.h>
#include <ks/ui_model/waveform.h>

#include "backend.h"
#include <QtQml/qqmlextensionplugin.h>

#include <QList>
#include <QMetaObject>
#include <QObject>
#include <QQmlApplicationEngine>
#include <QQmlError>
#include <QQuickWindow>
#include <QString>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

// Without it, the linker would leave the QML module out of a static library.
Q_IMPORT_QML_PLUGIN(KoolSpinPlugin)

namespace ks::ui {

std::expected<QQuickWindow*, std::string> load_window(QQmlApplicationEngine& engine,
                                                      std::string_view type) {
    std::string why;
    const QMetaObject::Connection connection = QObject::connect(
        &engine, &QQmlEngine::warnings, &engine, [&why](const QList<QQmlError>& warnings) {
            for (const QQmlError& warning : warnings) {
                why += (why.empty() ? "" : "\n") + warning.toString().toStdString();
            }
        });
    const qsizetype before = engine.rootObjects().size();
    engine.loadFromModule("KoolSpin", QString::fromUtf8(type));
    QObject::disconnect(connection);

    if (engine.rootObjects().size() == before) {
        return std::unexpected{why.empty() ? std::string{type} + " didn't load" : why};
    }
    auto* const window = qobject_cast<QQuickWindow*>(engine.rootObjects().constLast());
    if (window == nullptr) {
        return std::unexpected{std::string{type} + " isn't a window"};
    }
    return window;
}

namespace {

/// `engine`'s main window; null if it has none.
QQuickWindow* main_window(const QQmlApplicationEngine& engine) {
    return engine.rootObjects().isEmpty()
               ? nullptr
               : qobject_cast<QQuickWindow*>(engine.rootObjects().constLast());
}

} // namespace

void connect_window(QQmlApplicationEngine& engine, const std::filesystem::path& runtime_dir,
                    WindowEvents events, WindowOptions options) {
    auto* const backend = engine.singletonInstance<Backend*>("KoolSpin", "Backend");
    QQuickWindow* const window = main_window(engine);
    if (backend != nullptr && window != nullptr) {
        backend->start(*window, runtime_dir, std::move(events), options);
    }
}

MadeUpSession::MadeUpSession(QQmlApplicationEngine& engine, WindowEvents events)
    : backend_{engine.singletonInstance<Backend*>("KoolSpin", "Backend")} {
    if (QQuickWindow* const window = main_window(engine);
        backend_ != nullptr && window != nullptr) {
        backend_->follow(*window, std::move(events), {});
    }
}

void MadeUpSession::connect(const std::shared_ptr<client::Controls>& controls) {
    backend_->on_connected(controls);
}

void MadeUpSession::lose() {
    backend_->on_lost();
}

void MadeUpSession::set_files(const ipc::msg::DeckFiles& files) {
    backend_->on_files(files);
}

void MadeUpSession::set_waveform(std::uint64_t track_id,
                                 const std::shared_ptr<const ui_model::TrackWaveform>& waveform) {
    backend_->on_waveform(track_id, waveform);
}

} // namespace ks::ui
