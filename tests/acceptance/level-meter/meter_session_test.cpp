// SPDX-License-Identifier: GPL-3.0-or-later
// Acceptance test for specs/level-meter/spec.md: the meter in a real session, as
// `ks-play status` prints it (requirement 10). It runs kool_spin on the null
// backend, so it can't run in a build loop's sandbox.

#include "decode_support.h"
#include "play_support.h"
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <numbers>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace {

using ks::ks_play::test::run_play;
using ks::ks_play::test::status_field;
using ks::track_loading::test::eventually;
using ks::track_loading::test::Session;

/// A stereo track of a minute: a 440 Hz sine at half scale on the left, and at a
/// quarter on the right.
std::filesystem::path write_track(const std::filesystem::path& dir) {
    constexpr std::uint32_t kRate = 44'100;
    std::vector<std::int16_t> samples;
    samples.reserve(std::size_t{kRate} * 60 * 2);
    for (std::uint32_t frame = 0; frame < kRate * 60; ++frame) {
        const double value = std::sin(2.0 * std::numbers::pi * 440.0 * frame / kRate);
        samples.push_back(static_cast<std::int16_t>(std::lround(value * 16'384.0)));
        samples.push_back(static_cast<std::int16_t>(std::lround(value * 8'192.0)));
    }
    std::filesystem::path path = dir / "track.wav";
    ks::decode::test::write_wav_s16(path, kRate, 2, samples);
    return path;
}

} // namespace

TEST_CASE("Meter: a real session", "[meter][play]") {
    const Session session;
    const std::filesystem::path& dir = session.dir();
    const std::filesystem::path track = write_track(dir);
    const auto meter = [&dir](std::string_view field) {
        return status_field(dir, "meter", field).value_or("missing");
    };
    /// Whether both levels are within 0.1 dB of these.
    const auto at = [&meter](double left, double right) {
        const std::string found_left = meter("main_left_db");
        const std::string found_right = meter("main_right_db");
        return found_left != "missing" && found_right != "missing" &&
               std::abs(std::stod(found_left) - left) <= 0.1 &&
               std::abs(std::stod(found_right) - right) <= 0.1;
    };

    // Nothing plays.
    CHECK(meter("main_left_db") == "-inf");
    CHECK(meter("main_right_db") == "-inf");
    CHECK(meter("main_limited_frames") == "0");

    REQUIRE(run_play(dir, {"load", "0", track.string(), "--wait"}).status == 0);
    REQUIRE(run_play(dir, {"assign", "0", "thru"}).status == 0);
    REQUIRE(run_play(dir, {"play", "0"}).status == 0);
    CHECK(eventually([&] { return at(-6.02, -12.04); }));
    CHECK(meter("main_limited_frames") == "0");

    // 12 dB up, it's over the ceiling.
    REQUIRE(run_play(dir, {"trim", "0", "12"}).status == 0);
    CHECK(eventually([&] { return at(5.98, -0.04); }));
    CHECK(std::stoull(meter("main_limited_frames")) > 0);
}
