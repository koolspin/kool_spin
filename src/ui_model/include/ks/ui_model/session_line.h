// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// The line that says how the session is, and what closing the window does
/// (specs/ui-process/spec.md requirements 25 and 27).

#include <ks/client/snapshot.h>

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>

namespace ks::ui_model {

using Clock = std::chrono::steady_clock;

/// How long the engine's heartbeat stands still before the engine has gone.
inline constexpr std::chrono::seconds kEngineGoneAfter{2};

/// The UI's connection to a supervisor.
enum class Link : std::uint8_t {
    Never,     ///< There has been none yet.
    Connected, ///< There is one.
    Lost,      ///< There was one.
};

class SessionLine {
public:
    /// The connection is `link` now. A new connection forgets the heartbeat.
    void set_link(Link link) noexcept;
    [[nodiscard]] Link link() const noexcept { return link_; }

    /// The engine's heartbeat, read at `now`.
    void beat(std::uint64_t heartbeat, Clock::time_point now) noexcept;

    /// True unless the heartbeat has stood still for kEngineGoneAfter, or
    /// there has been none.
    [[nodiscard]] bool engine_alive(Clock::time_point now) const noexcept;

    /// A request was sent: the last one's failure is no longer shown.
    void request_sent() noexcept;
    /// A request failed: `text` is the whole line.
    void request_failed(std::string text);

    /// The line, or nothing while all is well.
    [[nodiscard]] std::string text(Clock::time_point now) const;

private:
    Link link_ = Link::Never;
    std::uint64_t heartbeat_ = 0;
    std::optional<Clock::time_point> changed_;
    std::string failure_;
};

/// What closing the window does, once the user has agreed if asked.
enum class Closing : std::uint8_t {
    Quit,        ///< Nothing but end this program.
    StopSession, ///< Ask kool_spin to stop, then quit.
    PauseDecks,  ///< Pause every deck through the ring, then quit.
};

struct CloseDecision {
    /// Ask first: music is playing.
    bool ask = false;
    Closing then = Closing::Quit;

    friend bool operator==(const CloseDecision&, const CloseDecision&) = default;
};

[[nodiscard]] CloseDecision close_decision(Link link, bool engine_alive,
                                           const client::Snapshot& snapshot);

} // namespace ks::ui_model
