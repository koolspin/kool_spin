// SPDX-License-Identifier: GPL-3.0-or-later
// Acceptance tests for specs/miniaudio-devices/spec.md requirement 7: on Core
// Audio, the output latency is what the device reports, and one buffer.

#include "core_audio_latency.h"

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <cstdint>
#include <limits>
#include <optional>

namespace {

using ks::engine::core_audio_latency;
using ks::engine::CoreAudioDelay;
using std::chrono::microseconds;
using std::chrono::nanoseconds;
using std::chrono::seconds;

} // namespace

TEST_CASE("Miniaudio: Core Audio's latency", "[miniaudio-devices]") {
    SECTION("the device's figures and one buffer") {
        // The MacBook Air's speakers, as measured on 2026-12-29, with 10 ms.
        const CoreAudioDelay speakers{.device = 60, .safety_offset = 48, .stream = 556};
        const std::optional<nanoseconds> latency = core_audio_latency(speakers, 480, 48'000);
        CHECK(latency > microseconds{23'833}); // no latency is less than any
        CHECK(latency < microseconds{23'834});
    }

    SECTION("each figure counts") {
        CHECK(core_audio_latency({}, 48, 48'000) == microseconds{1'000});
        CHECK(core_audio_latency({.device = 48}, 48, 48'000) == microseconds{2'000});
        CHECK(core_audio_latency({.safety_offset = 96}, 48, 48'000) == microseconds{3'000});
        CHECK(core_audio_latency({.stream = 144}, 48, 48'000) == microseconds{4'000});
    }

    SECTION("figures that can't be true give none") {
        constexpr std::uint32_t kMost = std::numeric_limits<std::uint32_t>::max();
        CHECK_FALSE(core_audio_latency({}, 480, 0).has_value());
        CHECK(core_audio_latency({.device = 47'520}, 480, 48'000) == seconds{1});
        CHECK_FALSE(core_audio_latency({.device = 47'521}, 480, 48'000).has_value());
        CHECK_FALSE(core_audio_latency({.device = kMost, .safety_offset = kMost, .stream = kMost},
                                       kMost, 48'000)
                        .has_value());
    }
}

#ifdef __APPLE__
// It only asks: opening the device could change its buffer for other programs.
TEST_CASE("Miniaudio: Core Audio says what the default output's delay is", "[miniaudio-devices]") {
    const std::optional<std::uint32_t> device = ks::engine::default_core_audio_output();
    if (!device.has_value()) {
        SKIP("this Mac has no output device");
    }
    const std::optional<CoreAudioDelay> delay = ks::engine::read_core_audio_delay(*device);
    REQUIRE(delay.has_value());
    CAPTURE(delay->device, delay->safety_offset, delay->stream);
    CHECK(core_audio_latency(*delay, 480, 48'000).has_value());
}

TEST_CASE("Miniaudio: Core Audio has no delay for a device that isn't there",
          "[miniaudio-devices]") {
    CHECK_FALSE(ks::engine::read_core_audio_delay(0).has_value());
}
#endif
