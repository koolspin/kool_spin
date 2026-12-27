// SPDX-License-Identifier: GPL-3.0-or-later

#include <ks/ui_model/frame_stats.h>

#include <ks/ui_model/playhead.h>

#include <algorithm>
#include <chrono>
#include <format>
#include <optional>
#include <string>
#include <utility>

namespace ks::ui_model {

std::optional<std::string> FrameStats::add(HostClock::time_point when,
                                           std::chrono::nanoseconds interval, bool moving) {
    const std::optional<HostClock::time_point> before =
        std::exchange(last_, moving ? std::optional{when} : std::nullopt);
    if (!moving || !before) {
        return std::nullopt;
    }
    const HostClock::duration took = when - *before;
    ++frames_;
    played_ += took;
    longest_ = std::max(longest_, took);
    // More than 1.5 intervals.
    if (interval.count() > 0 && 2 * took > 3 * interval) {
        ++late_;
    }
    if (played_ < kPeriod) {
        return std::nullopt;
    }
    using Seconds = std::chrono::duration<double>;
    const std::string rate =
        interval.count() > 0
            ? std::format("at {:.1f} Hz, {} late", 1.0 / Seconds{interval}.count(), late_)
            : std::string{"at an unknown refresh rate"};
    std::string line =
        std::format("frames: {} in {:.1f} s {}, the longest interval {:.1f} ms", frames_,
                    Seconds{played_}.count(), rate, Seconds{longest_}.count() * 1'000.0);
    frames_ = 0;
    late_ = 0;
    played_ = {};
    longest_ = {};
    return line;
}

} // namespace ks::ui_model
