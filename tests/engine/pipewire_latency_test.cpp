// SPDX-License-Identifier: GPL-3.0-or-later
// A block's latency by PipeWire's account (specs/pipewire-backend/spec.md
// requirement 11).
#include "pipewire_latency.h"

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <cstdint>
#include <limits>

namespace {

using ks::engine::pipewire_output_latency;
using ks::engine::PipeWireTiming;
using std::chrono::microseconds;
using std::chrono::milliseconds;
using std::chrono::nanoseconds;
using HostTime = std::chrono::steady_clock::time_point;

/// 10 hours since the machine started.
constexpr nanoseconds kCycle = std::chrono::hours{10};

/// 192 frames of delay at 44.1 kHz, as on the Inpulse 500.
PipeWireTiming timing() {
    return {.cycle_time = kCycle.count(),
            .delay = 192,
            .unit_numerator = 1,
            .unit_denominator = 44'100,
            .queued = 0,
            .buffered = 0,
            .sample_rate = 44'100};
}

HostTime after_cycle(nanoseconds elapsed) {
    return HostTime{kCycle + elapsed};
}

/// Whether `latency` is `expected`, to within a microsecond.
bool about(nanoseconds latency, nanoseconds expected) {
    return latency >= expected - microseconds{1} && latency <= expected + microseconds{1};
}

} // namespace

TEST_CASE("PipeWire latency: the delay, less the time since the cycle", "[pipewire-backend]") {
    CHECK(about(pipewire_output_latency(timing(), after_cycle({})), nanoseconds{4'353'741}));
    CHECK(about(pipewire_output_latency(timing(), after_cycle(milliseconds{1})),
                nanoseconds{3'353'741}));
    // The cycle's time can be a little ahead of the callback's.
    CHECK(about(pipewire_output_latency(timing(), after_cycle(milliseconds{-1})),
                nanoseconds{5'353'741}));
}

TEST_CASE("PipeWire latency: what the stream holds is at its own rate", "[pipewire-backend]") {
    PipeWireTiming held = timing();
    held.delay = 480;
    held.unit_denominator = 48'000; // 10 ms
    held.queued = 441;              // 10 ms
    held.buffered = 882;            // 20 ms
    CHECK(about(pipewire_output_latency(held, after_cycle({})), milliseconds{40}));
}

TEST_CASE("PipeWire latency: 0 if PipeWire doesn't say", "[pipewire-backend]") {
    PipeWireTiming unknown = timing();
    SECTION("the cycle's time") {
        unknown.cycle_time = 0;
    }
    SECTION("the unit") {
        unknown.unit_denominator = 0;
    }
    SECTION("the unit's numerator") {
        unknown.unit_numerator = 0;
    }
    CHECK(pipewire_output_latency(unknown, after_cycle({})) == nanoseconds{0});
}

TEST_CASE("PipeWire latency: kept between 0 and 1 s", "[pipewire-backend]") {
    CHECK(pipewire_output_latency(timing(), after_cycle(milliseconds{5})) == nanoseconds{0});

    PipeWireTiming extreme = timing();
    extreme.delay = std::numeric_limits<std::int64_t>::max();
    extreme.queued = std::numeric_limits<std::uint64_t>::max();
    CHECK(pipewire_output_latency(extreme, after_cycle({})) == std::chrono::seconds{1});
    extreme = timing();
    extreme.delay = std::numeric_limits<std::int64_t>::min();
    CHECK(pipewire_output_latency(extreme, after_cycle({})) == nanoseconds{0});
}
