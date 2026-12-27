// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// Private to ks::ui: bringing the window to the front (specs/ui-process/
/// spec.md requirements 13 and 29).

#include <QQuickWindow>
#include <QString>

namespace ks::ui {

/// Shows `window`, un-minimized and in front, as far as the desktop lets a
/// program do that. On Wayland, that takes `token`, an xdg-activation token
/// from the program that the user has just used.
void raise_window(QQuickWindow& window, const QString& token);

} // namespace ks::ui
