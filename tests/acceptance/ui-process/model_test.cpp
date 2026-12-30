// SPDX-License-Identifier: GPL-3.0-or-later
// Acceptance tests for specs/ui-process/spec.md: ks::ui_model, which decides
// what the window shows (requirements 19, 23 to 25, 27, and 28).

#include <ks/client/snapshot.h>
#include <ks/ipc/messages.h>
#include <ks/ipc/track_segment.h>
#include <ks/ui_model/decks.h>
#include <ks/ui_model/session_line.h>
#include <ks/ui_model/text.h>

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace ks::ui_model;
using ks::client::DeckInfo;
using ks::client::EngineInfo;
using ks::client::OutputState;
using ks::client::Snapshot;
using ks::ipc::msg::DeckFiles;

constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();
constexpr double kInf = std::numeric_limits<double>::infinity();

/// A DeckFiles with track `id`, at `path`, on the first deck.
DeckFiles first(std::uint64_t id, std::string path) {
    DeckFiles files;
    files.decks[0] = {.track_id = id, .path = std::move(path)};
    return files;
}

/// A deck with track `id`, 10 minutes long, 90.5 s into it.
DeckInfo loaded(std::uint64_t id) {
    return DeckInfo{.loaded = true,
                    .playing = false,
                    .waiting = false,
                    .complete = true,
                    .track_id = id,
                    .track_sample_rate = 44'100,
                    .track_frames = 27'000'000,
                    .frames_ready = 26'460'000,
                    .position = 90.5 * 44'100,
                    .rate = 1.0,
                    .cue = 0.0,
                    .host_time = {},
                    .output_latency = {}};
}

} // namespace

TEST_CASE("UI model", "[model]") {
    SECTION("times") {
        CHECK(time_text(0.0) == "0:00.0");
        CHECK(time_text(-0.0) == "0:00.0");
        CHECK(time_text(59.96) == "0:59.9");
        CHECK(time_text(185.25) == "3:05.2");
        CHECK(time_text(3'600.0) == "60:00.0");
        for (const double bad : {kNaN, kInf, -kInf, -0.1, 360'000.0, 1e300}) {
            CAPTURE(bad);
            CHECK(time_text(bad) == "-:--.-");
        }
    }

    SECTION("rates") {
        CHECK(rate_text(1.0) == "+0.0 %");
        CHECK(rate_text(0.99999) == "+0.0 %");
        CHECK(rate_text(1.02) == "+2.0 %");
        CHECK(rate_text(0.988) == "-1.2 %");
        CHECK(rate_text(4.0) == "+300.0 %");
        CHECK(rate_text(-1.0) == "-200.0 %");
        for (const double bad : {kNaN, kInf, -kInf, 4.1, -4.1, 1e300}) {
            CAPTURE(bad);
            CHECK(rate_text(bad) == "? %");
        }
    }

    SECTION("the output") {
        EngineInfo engine;
        CHECK(output_text(engine).empty());
        engine.heartbeat = 1;
        engine.sample_rate = 44'100;
        engine.state = OutputState::Playing;
        CHECK(output_text(engine) == "Output: playing, 44100 Hz");
        engine.state = OutputState::Freewheeling;
        CHECK(output_text(engine) == "Output: no device, 44100 Hz");
        engine.state = OutputState::Attaching;
        CHECK(output_text(engine) == "Output: starting, 44100 Hz");
        engine.state = OutputState::Stopped;
        engine.sample_rate = 0;
        CHECK(output_text(engine) == "Output: stopped");
    }

    SECTION("a deck") {
        TrackFiles files;
        files.update(first(7, "/music/a track.wav"));
        DeckInfo deck = loaded(7);
        CHECK(deck_text(deck, files) == DeckText{.name = "a track.wav",
                                                 .state = "paused",
                                                 .position = "1:30.5",
                                                 .length = "10:00.0",
                                                 .rate = "+0.0 %",
                                                 .loaded = true,
                                                 .playing = false});
        deck.playing = true;
        CHECK(deck_text(deck, files).state == "playing");
        CHECK(deck_text(deck, files).playing);
        deck.waiting = true;
        CHECK(deck_text(deck, files).state == "waiting");
        CHECK(deck_text(deck, files).playing);

        // Still being decoded: the estimate.
        deck.complete = false;
        deck.track_frames = 13'230'000;
        deck.frames_ready = 44'100;
        CHECK(deck_text(deck, files).length == "5:00.0");
        // Without one, there's room for the longest track.
        deck.track_frames = ks::ipc::kMaxTrackFrames;
        CHECK(deck_text(deck, files).length == "-:--.-");

        deck.position = kNaN;
        deck.rate = kInf;
        CHECK(deck_text(deck, files).position == "-:--.-");
        CHECK(deck_text(deck, files).rate == "? %");
        deck = loaded(7);
        deck.track_sample_rate = 0;
        CHECK(deck_text(deck, files).position == "-:--.-");
        CHECK(deck_text(deck, files).length == "-:--.-");

        // An empty deck, whatever else its block says.
        deck = loaded(7);
        deck.loaded = false;
        deck.playing = true;
        CHECK(deck_text(deck, files) == DeckText{.name = "empty",
                                                 .state = {},
                                                 .position = {},
                                                 .length = {},
                                                 .rate = {},
                                                 .loaded = false,
                                                 .playing = false});
    }

    SECTION("files and state, in either order") {
        TrackFiles files;
        CHECK_FALSE(files.path(1).has_value());
        // The engine first.
        CHECK(deck_text(loaded(1), files).name == "track 1");
        files.update(first(1, "/a.wav"));
        CHECK(deck_text(loaded(1), files).name == "a.wav");
        // The supervisor first: the engine still has the last track, or the
        // one before.
        files.update(first(2, "/b.wav"));
        files.update(first(3, "/c.wav"));
        files.update(DeckFiles{});
        CHECK(deck_text(loaded(1), files).name == "a.wav");
        CHECK(deck_text(loaded(2), files).name == "b.wav");
        CHECK(deck_text(loaded(3), files).name == "c.wav");

        // It doesn't remember without end, but what's on a deck stays.
        for (std::uint64_t id = 4; id <= 4 + TrackFiles::kMaxTracks; ++id) {
            DeckFiles next = first(id, "/more.wav");
            next.decks[1] = {.track_id = 3, .path = "/c.wav"};
            files.update(next);
        }
        CHECK_FALSE(files.path(1).has_value());
        CHECK(files.path(3) == "/c.wav");

        files.clear();
        CHECK_FALSE(files.path(3).has_value());
    }

    SECTION("the first state, for the log") {
        TrackFiles files;
        Snapshot snapshot;
        CHECK(showing_lines(snapshot, files) == std::vector<std::string>{"showing no loaded deck"});
        files.update(first(7, "/music/a.wav"));
        snapshot.decks[0] = loaded(7);
        snapshot.decks[0].playing = true;
        snapshot.decks[2] = loaded(9);
        CHECK(showing_lines(snapshot, files) ==
              std::vector<std::string>{"showing deck 1: playing /music/a.wav at 90.5 s",
                                       "showing deck 3: paused track 9 at 90.5 s"});
    }

    SECTION("the session's line") {
        const Clock::time_point start{std::chrono::hours{1}};
        constexpr std::chrono::milliseconds kStep{100};
        const std::string crashed =
            "kool_spin has crashed. The music plays on, and play and pause still work, but nothing "
            "can be loaded. Starting kool_spin again stops the music.";

        SessionLine line;
        CHECK(line.text(start) == "Connecting to kool_spin\u2026");
        CHECK_FALSE(line.engine_alive(start));

        line.set_link(Link::Connected);
        line.beat(10, start);
        CHECK(line.text(start).empty());
        CHECK(line.engine_alive(start));

        // A failure, until the next request.
        line.request_failed("Can't load on deck 2: it isn't a regular file");
        CHECK(line.text(start) == "Can't load on deck 2: it isn't a regular file");
        line.request_sent();
        CHECK(line.text(start).empty());

        // A connection that is there says all is well, even without beats: the
        // supervisor restarts the engine.
        CHECK(line.text(start + std::chrono::minutes{1}).empty());

        // The supervisor has gone, and the engine beats on.
        line.request_failed("Can't load on deck 2: it isn't a regular file");
        line.set_link(Link::Lost);
        line.beat(11, start + kStep);
        CHECK(line.text(start + kStep) == crashed);
        line.beat(11, start + std::chrono::seconds{2});
        CHECK(line.text(start + std::chrono::seconds{2}) == crashed);
        CHECK(line.engine_alive(start + std::chrono::seconds{2}));
        // Then it stands still.
        const Clock::time_point later = start + kStep + kEngineGoneAfter;
        line.beat(11, later);
        CHECK_FALSE(line.engine_alive(later));
        CHECK(line.text(later) == "kool_spin has stopped. Start it again.");

        // Another session: its heartbeat may well be the same.
        line.set_link(Link::Connected);
        CHECK_FALSE(line.engine_alive(later));
        line.beat(11, later);
        CHECK(line.engine_alive(later));
        CHECK(line.text(later).empty());
    }

    SECTION("closing the window") {
        Snapshot quiet;
        quiet.decks[1] = loaded(3);
        Snapshot loud = quiet;
        loud.decks[1].playing = true;

        using Decision = CloseDecision;
        CHECK(close_decision(Link::Never, false, Snapshot{}) == Decision{false, Closing::Quit});
        CHECK(close_decision(Link::Connected, true, quiet) ==
              Decision{false, Closing::StopSession});
        CHECK(close_decision(Link::Connected, true, loud) == Decision{true, Closing::StopSession});
        CHECK(close_decision(Link::Lost, true, loud) == Decision{true, Closing::PauseDecks});
        CHECK(close_decision(Link::Lost, true, quiet) == Decision{false, Closing::PauseDecks});
        // Its last state is an old one.
        CHECK(close_decision(Link::Lost, false, loud) == Decision{false, Closing::Quit});
    }
}
