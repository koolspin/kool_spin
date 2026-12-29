// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// How evenly the window's frames reach the display (specs/waveforms/spec.md
/// requirement 26).

#include <ks/ui_model/playhead.h>

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>

namespace ks::ui_model {

/// Counts frames, and the late ones, while a deck plays. Otherwise the window
/// draws only what changes, so the time between two frames says nothing. Nor
/// does it while the window is out of sight, and isn't drawn at all.
class FrameStats {
public:
    /// How much playing a line is about.
    static constexpr std::chrono::seconds kPeriod{10};

    /// A frame reached the display at `when`. The display refreshes every
    /// `interval`; 0 if that isn't known. `moving` is whether a deck plays.
    /// Called for each frame, in order. After each kPeriod of playing, the line
    /// for the log, such as `frames: 600 in 10.0 s at 60.0 Hz, 2 late, the
    /// longest interval 33.4 ms`.
    [[nodiscard]] std::optional<std::string> add(HostClock::time_point when,
                                                 std::chrono::nanoseconds interval, bool moving);

    /// The window went out of sight: the time until its next frame isn't
    /// counted.
    void hidden() noexcept { last_.reset(); }

private:
    /// The frame before, if a deck played.
    std::optional<HostClock::time_point> last_;
    /// Since the last line.
    std::uint64_t frames_ = 0;
    std::uint64_t late_ = 0;
    HostClock::duration played_{0};
    HostClock::duration longest_{0};
};

} // namespace ks::ui_model
