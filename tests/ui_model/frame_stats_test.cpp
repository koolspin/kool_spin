// SPDX-License-Identifier: GPL-3.0-or-later
// What ks-ui --frame-stats counts (specs/waveforms/spec.md requirement 26).

#include <ks/ui_model/frame_stats.h>

#include <ks/ui_model/playhead.h>

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <optional>
#include <string>

namespace {

using namespace std::chrono_literals;
using ks::ui_model::FrameStats;
using ks::ui_model::HostClock;

/// Frames at times that the test decides.
class Frames {
public:
    explicit Frames(std::chrono::nanoseconds interval) : interval_{interval} {}

    /// The next frame, `after` the one before.
    std::optional<std::string> next(std::chrono::nanoseconds after, bool moving = true) {
        now_ += after;
        return stats_.add(now_, interval_, moving);
    }

    void hide() { stats_.hidden(); }

private:
    FrameStats stats_;
    std::chrono::nanoseconds interval_;
    HostClock::time_point now_{1h};
};

} // namespace

TEST_CASE("Frame statistics: a line for every 10 s", "[model]") {
    Frames frames{10ms};
    for (int period = 0; period < 2; ++period) {
        CAPTURE(period);
        // The first frame of all has none before it.
        const int more = period == 0 ? 1 : 0;
        for (int frame = 0; frame < 999 + more; ++frame) {
            REQUIRE(!frames.next(10ms).has_value());
        }
        CHECK(frames.next(10ms) ==
              "frames: 1000 in 10.0 s at 100.0 Hz, 0 late, the longest interval 10.0 ms");
    }
}

TEST_CASE("Frame statistics: late frames", "[model]") {
    Frames frames{10ms};
    CHECK(!frames.next(0ms).has_value());
    CHECK(!frames.next(15ms).has_value()); // Not more than 1.5 intervals.
    CHECK(!frames.next(15'001us).has_value());
    CHECK(!frames.next(20ms).has_value());
    CHECK(frames.next(10s) ==
          "frames: 4 in 10.1 s at 100.0 Hz, 3 late, the longest interval 10000.0 ms");
}

TEST_CASE("Frame statistics: only while a deck plays", "[model]") {
    Frames frames{10ms};
    CHECK(!frames.next(0ms).has_value());
    CHECK(!frames.next(5s).has_value());
    CHECK(!frames.next(10ms, false).has_value());
    CHECK(!frames.next(1h, false).has_value());
    // The first to move, which had no reason to come sooner.
    CHECK(!frames.next(1h).has_value());
    CHECK(frames.next(5s) ==
          "frames: 2 in 10.0 s at 100.0 Hz, 2 late, the longest interval 5000.0 ms");
}

TEST_CASE("Frame statistics: not while the window is hidden", "[model]") {
    Frames frames{10ms};
    CHECK(!frames.next(0ms).has_value());
    CHECK(!frames.next(5s).has_value());
    frames.hide();
    // A deck plays on, and this is the first frame since.
    CHECK(!frames.next(20s).has_value());
    CHECK(frames.next(5s) ==
          "frames: 2 in 10.0 s at 100.0 Hz, 2 late, the longest interval 5000.0 ms");
}

TEST_CASE("Frame statistics: an unknown refresh rate", "[model]") {
    Frames frames{0ns};
    CHECK(!frames.next(0ms).has_value());
    CHECK(frames.next(10s) ==
          "frames: 1 in 10.0 s at an unknown refresh rate, the longest interval 10000.0 ms");
}
