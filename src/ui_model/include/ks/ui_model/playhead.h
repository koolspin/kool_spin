// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// Which track frame is under the playhead in a frame of the window
/// (specs/waveforms/spec.md requirements 2 to 5). Every value may be anything:
/// the engine's state is read from shared memory.

#include <ks/client/snapshot.h>

#include <chrono>
#include <cstdint>
#include <optional>

namespace ks::ui_model {

using HostClock = std::chrono::steady_clock;

/// How far a deck is moved from its published position, at most, in time.
inline constexpr std::chrono::milliseconds kMaxAhead{250};
/// How quickly the drawn position, and the frames' times, close their distance
/// to the right ones: a time constant.
inline constexpr std::chrono::milliseconds kSmoothing{150};
/// From this much of the track on, the drawn position jumps instead.
inline constexpr std::chrono::milliseconds kJump{30};

/// Where a deck is.
struct Audible {
    /// In track frames.
    double position = 0.0;
    /// It has reached kMaxAhead, or an end of what's decoded, so it stands
    /// still until the engine says something new.
    bool limited = false;

    friend bool operator==(const Audible&, const Audible&) = default;
};

/// What's heard from `deck` at `shown`, the time at which a frame is on the
/// screen (requirement 2). Nothing for an empty deck, or for a position, a
/// rate, or a sample rate that a deck can't have.
[[nodiscard]] std::optional<Audible> audible(const client::DeckInfo& deck,
                                             HostClock::time_point shown) noexcept;

/// One deck's drawn position (requirement 3).
class Playhead {
public:
    /// The track frame to draw at the playhead in the frame that is on the
    /// screen at `shown`, or nothing, as audible(). Called once per frame, with
    /// times that increase.
    [[nodiscard]] std::optional<double> advance(const client::DeckInfo& deck,
                                                HostClock::time_point shown) noexcept;

private:
    struct Last {
        std::uint64_t track_id = 0;
        HostClock::time_point shown;
        double position = 0.0;
        /// It has begun to play, but isn't heard yet.
        bool starting = false;
        bool playing = false;
    };
    std::optional<Last> last_;
};

/// When each frame is on the screen (requirement 4).
class FrameClock {
public:
    /// When the frame being drawn at `drawn` is on the screen, `delay` after
    /// it's drawn, on a display that refreshes every `interval`; 0 if that
    /// isn't known. Called once per frame.
    [[nodiscard]] HostClock::time_point next(HostClock::time_point drawn,
                                             std::chrono::nanoseconds interval,
                                             std::chrono::nanoseconds delay) noexcept;

private:
    std::optional<HostClock::time_point> last_;
};

} // namespace ks::ui_model
