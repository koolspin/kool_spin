// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// The main window (specs/qt-build/spec.md requirements 11 and 14).

#include <expected>
#include <string>
#include <string_view>

class QQmlApplicationEngine;
class QQuickWindow;

namespace ks::ui {

/// The main window's QML type, in the module `KoolSpin`.
inline constexpr std::string_view kMainWindow = "Main";

/// Loads `type`, a window, from the QML module `KoolSpin`, and shows it.
/// `engine` owns it. If it doesn't load, or isn't a window, returns why: what
/// QML said, on one or more lines.
[[nodiscard]] std::expected<QQuickWindow*, std::string>
load_window(QQmlApplicationEngine& engine, std::string_view type = kMainWindow);

} // namespace ks::ui
