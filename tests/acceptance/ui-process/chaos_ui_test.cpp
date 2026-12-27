// SPDX-License-Identifier: GPL-3.0-or-later
// Acceptance tests for specs/ui-process/spec.md: killing the real ks-ui, and
// killing kool_spin under it (ADR 0002, and the roadmap's exit criterion for
// Phase 3).

#include <ks/ipc/state.h>

#include "logs_support.h"
#include "relaunch_support.h"
#include "restart_support.h"
#include "ui_support.h"
#include "window_support.h"
#include <catch2/catch_test_macros.hpp>
#include <sys/types.h>
#include <unistd.h>

#include <algorithm>
#include <csignal>
#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace {

namespace restart = ks::engine_restart::test;
using namespace ks::ui_process::test;
using ks::supervisor_crash::test::launch_args;
using ks::supervisor_crash::test::new_session;
using ks::supervisor_crash::test::playing_deck;

/// The lines in `log`, a ks-ui.log, that say what a new window shows.
std::vector<std::string> showing(const std::filesystem::path& log) {
    std::vector<std::string> lines = ks::logs::test::read_lines(log);
    std::erase_if(lines, [](const std::string& line) { return !line.contains(" showing "); });
    return lines;
}

/// The seconds at the end of a `showing deck` line: `… at 12.3 s`.
double shown_at(const std::string& line) {
    const std::size_t at = line.rfind(" at ");
    REQUIRE(at != std::string::npos);
    return std::stod(line.substr(at + 4));
}

/// Where deck `deck` is, in seconds.
double seconds(const Playing& playing, std::size_t deck) {
    const auto state = require(playing.client.state.deck(deck));
    return restart::real_of(state.position) / kRate;
}

/// `--ui`, with the real ks-ui, which is next to kool_spin.
SessionOptions with_ui() {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    SessionOptions options;
    options.any_slot = true;
    options.supervisor = {"--ui"};
    return options;
}

/// The newest session's folder in `logs`.
std::filesystem::path newest(const std::filesystem::path& logs) {
    const std::vector<std::filesystem::path> folders = ks::logs::test::session_folders(logs);
    return folders.empty() ? logs / "no-session-yet" : folders.back();
}

} // namespace

TEST_CASE("Chaos: killing the UI leaves no gap", "[chaos][ui]") {
    const Files files;
    const std::filesystem::path sine = restart::write_sine(files.path(), "sine.wav", 300);
    const std::filesystem::path other = restart::write_constant(files.path(), "other.wav", 60);
    const auto playing = restart::start_playing(sine, with_ui());
    const Session& session = playing->session;
    const UiReaper reaper{session.logs()};
    const std::filesystem::path log = session.folder() / "ks-ui.log";
    REQUIRE(eventually([&] { return !showing(log).empty(); }, kLong));
    REQUIRE(restart::is_loaded(restart::load(playing->client, 1, other)));
    playing->play(0);
    REQUIRE(playing_deck(playing->client.state, 0).has_value());
    const restart::Watched watched = restart::watch(*playing);
    const pid_t engine = session.engine();
    const std::size_t before = showing(log).size();
    const std::vector<pid_t> first = started_uis(session.kool_spin_log());
    REQUIRE(first.size() == 1);

    const double earliest = seconds(*playing, 0);
    REQUIRE(::kill(first.front(), SIGKILL) == 0);
    REQUIRE(eventually([&] { return showing(log).size() >= before + 2; }, kLong));
    const double latest = seconds(*playing, 0);

    const std::vector<std::string> lines = showing(log);
    REQUIRE(lines.size() == before + 2);
    const std::string& deck1 = lines.at(before);
    const std::string& deck2 = lines.at(before + 1);
    CAPTURE(deck1, deck2, earliest, latest);
    CHECK(deck1.contains("showing deck 1: playing " + sine.string() + " at "));
    CHECK(shown_at(deck1) >= earliest - 0.1);
    CHECK(shown_at(deck1) <= latest + 0.1);
    CHECK(deck2.ends_with("showing deck 2: paused " + other.string() + " at 0.0 s"));

    const std::vector<pid_t> uis = started_uis(session.kool_spin_log());
    REQUIRE(uis.size() == 2);
    CHECK(ended(uis.front()));
    CHECK_FALSE(ended(uis.back()));
    CHECK(session.engine() == engine);
    REQUIRE(restart::records(*playing, kRate));
    restart::check_played_on(*playing, watched);
}

TEST_CASE("Chaos: the UI outlives the supervisor", "[chaos][ui]") {
    const Files files;
    const std::filesystem::path tone = restart::write_constant(files.path(), "tone.wav", 600);

    SECTION("a relaunch with a window of its own") {
        const auto playing = restart::start_playing(tone, with_ui());
        Session& session = playing->session;
        const UiReaper reaper{session.logs()};
        const std::filesystem::path log = session.folder() / "ks-ui.log";
        const std::filesystem::path old_folder = session.folder();
        REQUIRE(eventually([&] { return !showing(log).empty(); }, kLong));
        const pid_t old = started_uis(session.kool_spin_log()).at(0);
        const pid_t engine = session.engine();

        session.process().signal(SIGKILL);
        REQUIRE(session.process().wait() == 128 + SIGKILL);
        CHECK(ks::supervisor_crash::test::keeps_beating(playing->client.state));
        CHECK_FALSE(ended(old));

        const Launch launch{files.path(), launch_args(session.dir(), {"--ui", "--stop-previous"})};
        REQUIRE(new_session(session.dir(), engine));
        CHECK(eventually([&] { return ended(old); }, kLong));
        const std::filesystem::path folder = newest(session.logs());
        REQUIRE(folder != old_folder);
        REQUIRE(eventually([&] { return !showing(folder / "ks-ui.log").empty(); }, kLong));
        const std::vector<pid_t> uis = started_uis(folder / "kool_spin.log");
        REQUIRE(uis.size() == 1);
        CHECK_FALSE(ended(uis.front()));
        Client client = joined(session);
        CHECK(error_of(ask(client, msg::AttachUi{})) == refusal(uis.front()));
    }

    SECTION("a relaunch without one") {
        const auto playing = restart::start_playing(tone);
        Session& session = playing->session;
        playing->play(0);
        Window window{session.dir()};
        REQUIRE(window.says("deck1State", "playing"));
        const pid_t engine = session.engine();

        session.process().signal(SIGKILL);
        CHECK(window.says("sessionLine",
                          "kool_spin has crashed. The music plays on, and play and pause still "
                          "work, but nothing can be loaded. Starting kool_spin again stops the "
                          "music."));
        CHECK(window.window().isVisible());
        CHECK_FALSE(window.enabled("deck1Load"));
        CHECK(window.says("deck1State", "playing"));
        window.click("deck1Play");
        CHECK(window.says("deck1State", "paused"));
        const auto state = require(playing->client.state.deck(0));
        CHECK_FALSE(restart::playing(state));

        const Launch launch{files.path(), launch_args(session.dir(), {"--stop-previous"})};
        CHECK(window.says("sessionLine", ""));
        CHECK(window.until([&] { return window.enabled("deck1Load"); }));
        CHECK(session.engine() != engine);
        Client client = joined(session);
        CHECK(error_of(ask(client, msg::AttachUi{})) == refusal(::getpid()));
        // It's all new: the ring and the state too.
        window.fill("deck1Path", tone);
        window.click("deck1Load");
        CHECK(window.says("deck1State", "paused"));
        window.click("deck1Play");
        CHECK(window.says("deck1State", "playing"));
        CHECK(window.finished() == 0);
    }
}
