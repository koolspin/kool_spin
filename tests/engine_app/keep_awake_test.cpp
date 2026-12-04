// SPDX-License-Identifier: GPL-3.0-or-later
// The engine's side of keeping the machine awake (specs/health-checks/spec.md
// requirements 21 and 26): --keep-awake-fd, and the health pass's awake
// check, which fails while a deck is loaded and sleep isn't blocked.
#include <ks/engine/audio_events.h>
#include <ks/engine_app/health.h>
#include <ks/engine_app/options.h>
#include <ks/ipc/log.h>
#include <ks/ipc/state.h>

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <expected>
#include <string>
#include <string_view>
#include <vector>

namespace {

using ks::engine::EventLine;
using ks::engine_app::HealthMonitor;
using ks::engine_app::HealthReadings;
using ks::engine_app::Options;

/// Readings in which every check but the awake one is unknown, or passes.
HealthReadings readings(std::uint64_t awake, bool deck_loaded) {
    HealthReadings readings;
    readings.awake = awake;
    readings.deck_loaded = deck_loaded;
    return readings;
}

/// The lines among `lines` that mention keeping awake or sleep.
std::vector<EventLine> awake_lines(const std::vector<EventLine>& lines) {
    std::vector<EventLine> found;
    for (const EventLine& line : lines) {
        if (line.text.find("sleep") != std::string::npos ||
            line.text.find("keeping awake") != std::string::npos) {
            found.push_back(line);
        }
    }
    return found;
}

} // namespace

TEST_CASE("Keep awake: the health pass's check", "[health][awake]") {
    HealthMonitor monitor;
    auto now = HealthMonitor::Clock::now();
    const auto next = [&] { return now += std::chrono::seconds{1}; };

    // Unknown until the first KeepAwake, loaded or not.
    CHECK(awake_lines(monitor.pass(next(), readings(ks::ipc::kAwakeUnknown, true))).empty());
    CHECK((monitor.state().known & ks::ipc::kHealthAwake) == 0);
    CHECK((monitor.state().failing & ks::ipc::kHealthAwake) == 0);
    CHECK(monitor.state().awake == ks::ipc::kAwakeUnknown);

    // Not blocked with no deck loaded is fine.
    CHECK(awake_lines(monitor.pass(next(), readings(ks::ipc::kAwakeNotBlocked, false))).empty());
    CHECK((monitor.state().known & ks::ipc::kHealthAwake) != 0);
    CHECK((monitor.state().failing & ks::ipc::kHealthAwake) == 0);
    CHECK(monitor.state().awake == ks::ipc::kAwakeNotBlocked);

    // Blocked with a deck loaded is fine.
    CHECK(awake_lines(monitor.pass(next(), readings(ks::ipc::kAwakeBlocked, true))).empty());
    CHECK((monitor.state().failing & ks::ipc::kHealthAwake) == 0);
    CHECK(monitor.state().awake == ks::ipc::kAwakeBlocked);

    // Not blocked with a deck loaded fails, and is logged once.
    const std::vector<EventLine> failed =
        awake_lines(monitor.pass(next(), readings(ks::ipc::kAwakeNotBlocked, true)));
    REQUIRE(failed.size() == 1);
    CHECK(failed.front().level == ks::ipc::LogLevel::Warning);
    CHECK(failed.front().text == "health: the machine may sleep while a deck is loaded");
    CHECK((monitor.state().failing & ks::ipc::kHealthAwake) != 0);
    CHECK(awake_lines(monitor.pass(next(), readings(ks::ipc::kAwakeNotBlocked, true))).empty());

    // And recovers once.
    const std::vector<EventLine> recovered =
        awake_lines(monitor.pass(next(), readings(ks::ipc::kAwakeBlocked, true)));
    REQUIRE(recovered.size() == 1);
    CHECK(recovered.front().level == ks::ipc::LogLevel::Info);
    CHECK(recovered.front().text == "health: keeping awake is fine again");
    CHECK((monitor.state().failing & ks::ipc::kHealthAwake) == 0);

    // A value that isn't a state reads as unknown.
    static_cast<void>(monitor.pass(next(), readings(7, true)));
    CHECK((monitor.state().known & ks::ipc::kHealthAwake) == 0);
    CHECK(monitor.state().awake == ks::ipc::kAwakeUnknown);
}

TEST_CASE("Keep awake: --keep-awake-fd", "[options][awake]") {
    // With the options every engine is given.
    const auto parse = [](std::vector<std::string_view> args) {
        args.insert(args.begin(),
                    {"--supervisor-fd", "3", "--state-fd", "4", "--runtime-dir", "/tmp"});
        return ks::engine_app::parse_options(args);
    };
    const std::expected<Options, std::string> given = parse({"--keep-awake-fd", "9"});
    REQUIRE(given.has_value());
    CHECK(given->keep_awake_fd == 9);
    CHECK_FALSE(parse({}).value().keep_awake_fd.has_value());
    CHECK_FALSE(parse({"--keep-awake-fd", "9", "--keep-awake-fd", "9"}).has_value());
    CHECK_FALSE(parse({"--keep-awake-fd", "x"}).has_value());
    CHECK_FALSE(parse({"--keep-awake-fd"}).has_value());
    CHECK(ks::engine_app::usage().find("--keep-awake-fd") != std::string::npos);
}
