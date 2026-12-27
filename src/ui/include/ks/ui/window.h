// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// The main window (specs/qt-build/spec.md requirements 11 and 14), and
/// connecting it to kool_spin (specs/ui-process/spec.md requirements 18 to 27).

#include <chrono>
#include <expected>
#include <filesystem>
#include <functional>
#include <optional>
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

/// What a developer can ask of the window (specs/waveforms/spec.md requirements
/// 5 and 26).
struct WindowOptions {
    /// How long after a frame is drawn it's on the screen; the platform's
    /// default without one.
    std::optional<std::chrono::milliseconds> display_delay;
    /// Log a line about the frames drawn, every 10 s.
    bool frame_stats = false;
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
/// that closing the window asks, `closeKeep` and `closeStop`. In the waveform
/// area (specs/waveforms/spec.md): the texts `deckNTempo`, and `deckNWaveform`,
/// which says why there's no waveform; and `waveforms`, the area itself, over
/// which `waveformsText` says that it can't be drawn at all.
void connect_window(QQmlApplicationEngine& engine, const std::filesystem::path& runtime_dir,
                    WindowEvents events, WindowOptions options = {});

} // namespace ks::ui
