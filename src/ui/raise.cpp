// SPDX-License-Identifier: GPL-3.0-or-later

#include "raise.h"

#include <QGuiApplication>
#include <QQuickWindow>
#include <QString>
#include <Qt>
#include <QtGlobal>

namespace ks::ui {

void raise_window(QQuickWindow& window, const QString& token) {
    window.setWindowStates(window.windowStates() & ~Qt::WindowMinimized);
    window.show();
    // Qt's Wayland platform reads this whenever a window asks to be activated,
    // not only when the program starts, and then unsets it. Set empty, it
    // clears one that ks-ui started with.
    if (QGuiApplication::platformName().startsWith(QLatin1StringView{"wayland"})) {
        qputenv("XDG_ACTIVATION_TOKEN", token.toUtf8());
    }
    window.raise();
    window.requestActivate();
}

} // namespace ks::ui
