// SPDX-License-Identifier: GPL-3.0-or-later
// Acceptance tests for specs/level-meter/spec.md: the meter's scale and its
// light, without Qt (requirements 12, 14, and 16).

#include <ks/client/snapshot.h>
#include <ks/ipc/state.h>
#include <ks/ui_model/meter.h>
#include <ks/ui_model/session_line.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <cmath>
#include <cstdint>
#include <limits>

namespace {

using Catch::Approx;
using ks::client::MeterInfo;
using ks::ui_model::Clock;
using ks::ui_model::kLimitHold;
using ks::ui_model::Meter;
using ks::ui_model::meter_part;
using ks::ui_model::meter_part_of_db;
using std::chrono::milliseconds;

constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();
constexpr double kInfinity = std::numeric_limits<double>::infinity();
constexpr Clock::time_point kStart{std::chrono::hours{1}};

double gain_of(double decibels) {
    return std::pow(10.0, decibels / 20.0);
}

MeterInfo limited(std::uint64_t frames) {
    return {.main_left = 0.5, .main_right = 0.5, .main_limited_frames = frames};
}

} // namespace

TEST_CASE("Meter: the scale", "[meter][ui_model]") {
    CHECK(ks::ui_model::kMeterLowDb == -36.0);
    CHECK(ks::ui_model::kMeterHighDb == 6.0);
    CHECK(ks::ui_model::kMeterLoudDb == -6.0);

    // Each dB is as wide as the next.
    for (int decibels = -36; decibels <= 6; ++decibels) {
        CAPTURE(decibels);
        const double part = (decibels + 36) / 42.0;
        CHECK(meter_part_of_db(decibels) == Approx(part).margin(1e-12));
        CHECK(meter_part(gain_of(decibels)) == Approx(part).margin(1e-9));
    }

    // Beyond its ends, and what isn't a level.
    for (const double decibels : {-36.1, -1e300, -kInfinity, kNaN}) {
        CAPTURE(decibels);
        CHECK(meter_part_of_db(decibels) == 0.0);
    }
    for (const double decibels : {6.1, 1e300, kInfinity}) {
        CAPTURE(decibels);
        CHECK(meter_part_of_db(decibels) == 1.0);
    }
    for (const double level : {0.0, -0.0, -1.0, -kInfinity, kNaN, 1e-300}) {
        CAPTURE(level);
        CHECK(meter_part(level) == 0.0);
    }
    for (const double level : {2.0, 1e300, kInfinity}) {
        CAPTURE(level);
        CHECK(meter_part(level) == 1.0);
    }

    // The bars, each its own.
    Meter meter;
    CHECK(meter.left() == 0.0);
    CHECK(meter.right() == 0.0);
    meter.follow({.main_left = gain_of(-15.0), .main_right = 1.0, .main_limited_frames = 0},
                 kStart);
    CHECK(meter.left() == Approx(0.5));
    CHECK(meter.right() == Approx(36.0 / 42.0));
    meter.follow({.main_left = kNaN, .main_right = kInfinity, .main_limited_frames = 0}, kStart);
    CHECK(meter.left() == 0.0);
    CHECK(meter.right() == 1.0);
}

TEST_CASE("Meter: the light", "[meter][ui_model]") {
    CHECK(kLimitHold == std::chrono::seconds{1});
    Meter meter;
    CHECK(!meter.limiting(kStart));

    SECTION("while the count grows, and for 1 s after") {
        // A large count says nothing the first time.
        meter.follow(limited(1'000'000), kStart);
        CHECK(!meter.limiting(kStart));
        meter.follow(limited(1'000'000), kStart + milliseconds{16});
        CHECK(!meter.limiting(kStart + milliseconds{16}));

        // One frame is enough.
        meter.follow(limited(1'000'001), kStart + milliseconds{100});
        CHECK(meter.limiting(kStart + milliseconds{100}));
        meter.follow(limited(1'000'500), kStart + milliseconds{600});
        for (const int after : {616, 1'100, 1'599}) {
            CAPTURE(after);
            meter.follow(limited(1'000'500), kStart + milliseconds{after});
            CHECK(meter.limiting(kStart + milliseconds{after}));
        }
        meter.follow(limited(1'000'500), kStart + milliseconds{1'600});
        CHECK(!meter.limiting(kStart + milliseconds{1'600}));
    }

    SECTION("a new engine counts from 0") {
        meter.follow(limited(500), kStart);
        meter.follow(limited(20), kStart + milliseconds{16});
        CHECK(!meter.limiting(kStart + milliseconds{16}));
        meter.follow(limited(21), kStart + milliseconds{32});
        CHECK(meter.limiting(kStart + milliseconds{32}));
    }

    SECTION("an engine that has gone") {
        meter.follow(limited(1), kStart);
        meter.follow(limited(2), kStart + milliseconds{16});
        REQUIRE(meter.limiting(kStart + milliseconds{16}));
        REQUIRE(meter.left() > 0.0);
        meter.lose();
        CHECK(!meter.limiting(kStart + milliseconds{16}));
        CHECK(meter.left() == 0.0);
        CHECK(meter.right() == 0.0);
        // The next one's first count says nothing either.
        meter.follow(limited(300), kStart + milliseconds{100});
        CHECK(!meter.limiting(kStart + milliseconds{100}));
        CHECK(meter.left() > 0.0);
    }
}
