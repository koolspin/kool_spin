// SPDX-License-Identifier: GPL-3.0-or-later

#include <ks/ui/window.h>

#include <QtQml/qqmlextensionplugin.h>

#include <QList>
#include <QMetaObject>
#include <QObject>
#include <QQmlApplicationEngine>
#include <QQmlError>
#include <QQuickWindow>
#include <QString>
#include <expected>
#include <filesystem>
#include <string>
#include <string_view>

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

// A stub, until specs/ui-process/spec.md is built.
void connect_window(QQmlApplicationEngine& /*engine*/, const std::filesystem::path& /*runtime_dir*/,
                    WindowEvents /*events*/) {}

} // namespace ks::ui
