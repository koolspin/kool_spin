// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// The main window (specs/qt-build/spec.md requirements 11 and 14), and
/// connecting it to kool_spin (specs/ui-process/spec.md requirements 18 to 27).

#include <expected>
#include <filesystem>
#include <functional>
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

/// What connect_window() reports to.
struct WindowEvents {
    /// A line for ks-ui's log. Called on the main thread.
    std::function<void(std::string_view line)> log;
    /// The program should end, with exit status 0: the window was closed, the
    /// session has stopped, or another UI has taken over. Called once, on the
    /// main thread.
    std::function<void()> finished;
};

/// Connects `engine`'s main window, which load_window() has loaded, to the
/// kool_spin in `runtime_dir`, and keeps it connected: returns at once, and
/// does the rest from the event loop, until `engine` is destroyed. Until this
/// is called, the window shows that it's connecting.
///
/// The window's items that tests use have these object names, with a deck's
/// number, 1 to 4, for N: the texts `sessionLine`, `outputText`, `deckNName`,
/// `deckNState`, `deckNPosition`, `deckNLength`, and `deckNRate`; the field
/// `deckNPath`; the buttons `deckNLoad` and `deckNPlay`; and, in the question
/// that closing the window asks, `closeKeep` and `closeStop`.
void connect_window(QQmlApplicationEngine& engine, const std::filesystem::path& runtime_dir,
                    WindowEvents events);

} // namespace ks::ui
