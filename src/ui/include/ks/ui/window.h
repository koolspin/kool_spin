// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// The main window (specs/qt-build/spec.md requirements 11 and 14), and
/// connecting it to kool_spin (specs/ui-process/spec.md requirements 18 to 27).

#include <ks/client/controls.h>
#include <ks/ipc/messages.h>
#include <ks/ui_model/waveform.h>

#include <chrono>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

class QQmlApplicationEngine;
class QQuickWindow;

namespace ks::ui {

class Backend;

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
/// number, 1 to 4, for N:
/// - The window: the texts `outputText` and `sessionLine`, and the buttons
///   `showTwo` and `showFour`. In the question that closing the window asks,
///   `closeKeep` and `closeStop`.
/// - The waveforms: `waveforms`, the area itself, over which `waveformsText` says
///   that it can't be drawn at all. In each row, the texts `deckNTempo`, and
///   `deckNWaveform`, which says why there's no waveform; and `deckNRowCue`, the
///   cue point's line.
/// - A deck's panel, `deckNPanel`: the texts `deckNName`, `deckNPanelTempo`,
///   `deckNPosition`, `deckNLeft`, `deckNLength`, `deckNState`, and `deckNRate`;
///   `deckNOverview`, with its lines `deckNOverviewPosition` and
///   `deckNOverviewCue`; the buttons `deckNCue`, `deckNPlay`, `deckNSlower`, and
///   `deckNFaster`; and the slider `deckNTempoSlider`. For its channel of the
///   mixer: the sliders `deckNFader` and `deckNTrim`, the text `deckNTrimText`,
///   and the buttons `deckNPhones`, `deckNSideA`, `deckNSideThru`, and
///   `deckNSideB`.
/// - Between the panels, `mixerStrip`: the sliders `mainLevel`, `headphoneLevel`,
///   `cueMix`, and `crossfader`, and the texts `mainLevelText` and
///   `headphoneLevelText`.
/// - The library's place, `library`: the field `deckNPath`, and the button
///   `deckNLoad`.
void connect_window(QQmlApplicationEngine& engine, const std::filesystem::path& runtime_dir,
                    WindowEvents events, WindowOptions options = {});

/// A session that a test makes up, in place of a connection to kool_spin
/// (specs/deck-views/spec.md requirement 29): without a socket, a thread, or an
/// analysis, so that a test of the window can run anywhere. Everything is on the
/// main thread. The window can't load anything, and closing it just ends it.
class MadeUpSession {
public:
    /// Has `engine`'s main window, which load_window() has loaded, follow this
    /// session instead of connect_window()'s. `engine` must outlive it.
    MadeUpSession(QQmlApplicationEngine& engine, WindowEvents events);

    /// There's a session, over `controls`, from client::make_controls().
    void connect(const std::shared_ptr<client::Controls>& controls);
    /// The connection to kool_spin is lost. The engine may play on.
    void lose();
    /// What the supervisor says is on the decks.
    void set_files(const ipc::msg::DeckFiles& files);
    /// Track `track_id` has been analyzed.
    void set_waveform(std::uint64_t track_id,
                      const std::shared_ptr<const ui_model::TrackWaveform>& waveform);

private:
    Backend* backend_ = nullptr;
};

} // namespace ks::ui
