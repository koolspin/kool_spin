// SPDX-License-Identifier: GPL-3.0-or-later
// Acceptance tests for specs/harness/spec.md: playing a script through a
// device, on miniaudio's null backend (requirements 25 to 28). Under the
// rtsan preset, RealtimeSanitizer checks the engine's audio thread here.

#include <ks/engine/miniaudio_backend.h>
#include <ks/harness/run.h>
#include <ks/harness/script.h>
#include <ks/harness/tracks.h>

#include "hardware.h"
#include "test_support.h"
#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

namespace {

using ks::engine::MiniaudioBackends;
using ks::harness::DeviceOptions;
using ks::harness::flags_problem;
using ks::harness::play_on_device;
using ks::harness::read_script;
using ks::harness::Report;
using ks::harness::Script;
using ks::harness::ScriptError;
using ks::harness::TrackSet;
using ks::harness::test::error_text;

using Clock = std::chrono::steady_clock;
using std::chrono::milliseconds;

/// The null device at 48 kHz, stereo. Blocks of 512 frames last 10.7 ms, so
/// a busy test runner has room before a block counts as late.
const DeviceOptions kNullDevice{.backends = MiniaudioBackends::Null,
                                .sample_rate = 48'000,
                                .channels = 2,
                                .period_frames = 512};

struct Prepared {
    Script script;
    TrackSet tracks;
};

Prepared prepare(const std::string& text) {
    std::expected<Script, ScriptError> script = read_script(text, "/");
    CAPTURE(error_text(script));
    REQUIRE(script.has_value());
    std::expected<TrackSet, std::string> tracks = TrackSet::prepare(*script);
    CAPTURE(error_text(tracks));
    REQUIRE(tracks.has_value());
    return Prepared{.script = std::move(*script), .tracks = std::move(*tracks)};
}

/// Plays `prepared`, and how long that took, in seconds.
struct Played {
    Report report;
    std::string out;
    double took = 0.0;
};

Played play(const Prepared& prepared, const std::atomic<bool>& stop) {
    std::ostringstream out;
    const Clock::time_point started = Clock::now();
    const std::expected<Report, std::string> report =
        play_on_device(prepared.script, prepared.tracks, kNullDevice, stop, out);
    const double took = std::chrono::duration<double>(Clock::now() - started).count();
    CAPTURE(error_text(report), out.str());
    REQUIRE(report.has_value());
    return Played{.report = report.value_or(Report{}), .out = out.str(), .took = took};
}

/// How much more than the time that passed a device may have played: it's
/// handed blocks before they're due. No machine makes it play more.
constexpr double kAhead = 0.1;

/// How often `text` has `part`.
std::uint64_t count_of(const std::string& text, std::string_view part) {
    std::uint64_t count = 0;
    for (std::size_t at = text.find(part); at != std::string::npos; at = text.find(part, at + 1)) {
        ++count;
    }
    return count;
}

/// A 1-second script. The last command comes 1 ms before the end: it's still
/// sent, and the harness waits for the engine to read it before stopping.
Prepared one_second() {
    return prepare("track tone sine 1000 5\n"
                   "0 load 1 tone\n"
                   "0 play 1\n"
                   "0.5 rate 1 1.01\n"
                   "0.999 fader 1 0.9\n"
                   "1 end\n");
}

Prepared ten_seconds() {
    return prepare("track tone sine 1000 20\n"
                   "0 load 1 tone\n"
                   "0 play 1\n"
                   "10 end\n");
}

/// Plays ten_seconds(), and sets the stop flag 200 ms in. Returns what it
/// played, and how long after the flag it returned.
std::pair<Played, milliseconds> stopped_early() {
    const Prepared prepared = ten_seconds();
    std::atomic<bool> stop{false};
    std::atomic<Clock::rep> stopped_at{0};
    std::thread stopper{[&stop, &stopped_at] {
        std::this_thread::sleep_for(milliseconds{200});
        stopped_at.store(Clock::now().time_since_epoch().count());
        stop.store(true);
    }};
    Clock::time_point returned;
    Played played;
    try {
        played = play(prepared, stop);
        returned = Clock::now();
    } catch (...) { // A REQUIRE failed.
        stopper.join();
        throw;
    }
    stopper.join();
    const Clock::time_point flagged{Clock::duration{stopped_at.load()}};
    return {std::move(played), std::chrono::duration_cast<milliseconds>(returned - flagged)};
}

} // namespace

TEST_CASE("Device: playing a script on the null backend", "[harness]") {
    const std::atomic<bool> stop{false};
    const Played played = play(one_second(), stop);
    const Report& report = played.report;
    CAPTURE(played.out, played.took, report.played_seconds, report.late_blocks,
            report.commands_read);

    CHECK(!report.stopped_early);
    CHECK(report.blocks_rendered > 0);
    CHECK(report.non_finite_samples == 0);
    CHECK(report.commands_sent == 3);
    CHECK(report.commands_read == 3);
    CHECK(report.commands_rejected == 0);
    // Apart from late blocks, which a busy machine can cause, the report flags
    // nothing.
    Report untimed = report;
    untimed.late_blocks = 0;
    CHECK(!flags_problem(untimed));
    // Device mode plays in real time, so a late block is a problem.
    Report late = report;
    late.late_blocks = 1;
    CHECK(flags_problem(late));

    // It names the device, and shows the output starting to play, and each
    // device loss that it counts: a device held up is one.
    CHECK(played.out.find("NULL Playback Device") != std::string::npos);
    CHECK(played.out.find(": Playing\n") != std::string::npos);
    CHECK(report.device_losses == count_of(played.out, ": Freewheeling\n"));

    // It played to the script's end, and no faster than real time. 30 s is a
    // hang.
    CHECK(played.took >= 1.0);
    CHECK(played.took < 30.0);
    CHECK(report.played_seconds <= played.took + kAhead);
}

TEST_CASE("Device: timing a script", "[harness][hardware]") {
    ks::test::hardware_test_only();
    const std::atomic<bool> stop{false};
    const Played played = play(one_second(), stop);
    const Report& report = played.report;
    CAPTURE(played.out);
    ks::test::report_measurement("device mode, a 1 s script returned after", played.took * 1'000.0,
                                 "ms", 3'000);
    ks::test::report_measurement("device mode, played of a 1 s script",
                                 report.played_seconds * 1'000.0, "ms", 1'250);
    ks::test::report_measurement("device mode, late blocks",
                                 static_cast<double>(report.late_blocks), "blocks", 0);
    CHECK(played.took < 3.0);
    CHECK(report.played_seconds >= 0.9);
    CHECK(report.played_seconds <= 1.25);
    CHECK(report.commands_read == 3);
    CHECK(report.late_blocks == 0);
    CHECK(report.device_losses == 0);
}

TEST_CASE("Device: stopping early", "[harness]") {
    const auto [played, after] = stopped_early();
    CAPTURE(played.out, played.took, after.count());
    CHECK(played.report.stopped_early);
    CHECK(played.report.played_seconds <= played.took + kAhead);
    // 5 s is a hang. The script had nearly 10 s left.
    CHECK(after < milliseconds{5'000});
}

TEST_CASE("Device: timing an early stop", "[harness][hardware]") {
    ks::test::hardware_test_only();
    const auto [played, after] = stopped_early();
    CAPTURE(played.out, played.report.played_seconds);
    ks::test::report_measurement("device mode, returned after a stop",
                                 static_cast<double>(after.count()), "ms", 500);
    CHECK(after <= milliseconds{500});
    CHECK(played.report.played_seconds > 0.1);
    CHECK(played.report.played_seconds < 1.0);
}
