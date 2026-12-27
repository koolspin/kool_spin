// SPDX-License-Identifier: GPL-3.0-or-later
// Acceptance tests for specs/ui-process/spec.md: kool_spin starting, watching,
// and stopping its UI (requirements 1 to 14), with ks_ui_probe in ks-ui's
// place. Every test starts kool_spin, so none can run in a build loop's
// sandbox.

#include <ks/ipc/command.h>
#include <ks/ipc/messages.h>
#include <ks/ipc/state.h>

#include "play_support.h"
#include "ui_support.h"
#include <catch2/catch_test_macros.hpp>
#include <sys/types.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <expected>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <variant>
#include <vector>

namespace {

using namespace ks::ui_process::test;
using ks::engine_restart::test::is_loaded;
using ks::engine_restart::test::load;
using ks::engine_restart::test::start_playing;
using ks::engine_restart::test::write_constant;
using ks::supervisor_crash::test::playing_deck;

/// Longer than any test runs: every engine or UI exit counts together.
const std::vector<std::string> kOneWindow{"--crash-window", "3600000"};

/// True where a sanitizer's runtime opens a descriptor of its own in the probe
/// before main(), as spawn_test.cpp says: on macOS.
constexpr bool kRuntimeOpensOne =
#ifdef __APPLE__
    ks::engine_restart::test::kSlowSanitizer;
#else
    false;
#endif

/// The next DeckFiles that `client` gets, skipping anything else, or nothing
/// within 5 s.
std::optional<msg::DeckFiles> next_files(Client& client) {
    for (;;) {
        std::optional<Received> received = ks::processes::test::receive(client.connection);
        if (!received) {
            return std::nullopt;
        }
        if (const auto* const files = std::get_if<msg::DeckFiles>(&received->message.body)) {
            CHECK(received->message.request_id == 0);
            return *files;
        }
    }
}

/// The body of `received`, which must be a `T`.
template <typename T>
T body_of(const std::optional<Received>& received) {
    REQUIRE(holds<T>(received));
    return received ? std::get<T>(received->message.body) : T{};
}

/// What `client` is told when it asks which files are on the decks.
msg::DeckFiles ask_files(Client& client) {
    return body_of<msg::DeckFiles>(ask(client, msg::WatchDecks{}));
}

/// The track ID that loading `path` onto `deck` gives.
std::uint64_t load_track(Client& client, std::uint32_t deck, const std::filesystem::path& path) {
    return body_of<msg::FileLoaded>(load(client, deck, path)).track_id;
}

/// Waits for `session` to say that its UI has failed too often.
void wait_until_given_up(const Session& session) {
    const bool gave_up = eventually([&] { return says(session.kool_spin_log(), kGaveUp); }, kLong);
    CAPTURE(ks::logs::test::read_lines(session.kool_spin_log()));
    REQUIRE(gave_up);
}

/// True if `session`'s supervisor answers.
bool answers(const Session& session) {
    std::expected<Client, std::string> client = join(session.dir(), "looker");
    return client && holds<msg::Pong>(ask(*client, msg::Ping{}));
}

} // namespace

TEST_CASE("UI process: started with --ui", "[ui]") {
    const ProbeFolder probe;

    SECTION("with it") {
        const Session session{with_probe()};
        const pid_t pid = probe.wait_for("attached");
        const auto report = ks::processes::test::wait_for_report(probe.report());
        REQUIRE(report.has_value());
        CHECK(report->pid == pid);
        CHECK(report->pgid == pid);
        CHECK(report->args ==
              std::vector<std::string>{"--runtime-dir", session.dir().string(), "--log-fd", "3"});
        std::vector<int> fds;
        for (const auto& [fd, file] : report->fds) {
            static_cast<void>(file);
            fds.push_back(fd);
        }
        if (kRuntimeOpensOne && fds.size() == 5) {
            fds.pop_back(); // the highest: the report is in order
        }
        CHECK(fds == std::vector<int>{0, 1, 2, 3});

        // Once, after the engine was ready.
        const std::vector<std::string> lines = ks::logs::test::read_lines(session.kool_spin_log());
        const auto line_with = [&lines](std::string_view text) {
            return std::ranges::find_if(
                lines, [text](const std::string& line) { return line.contains(text); });
        };
        CHECK(started_uis(session.kool_spin_log()) == std::vector<pid_t>{pid});
        CHECK(line_with("ks-engine is ready") < line_with("started ks-ui"));

        // Its log.
        const std::filesystem::path log = session.folder() / "ks-ui.log";
        const auto line =
            ks::logs::test::wait_for_line(log, "info", std::format("the probe {} was here", pid));
        CHECK(line.has_value());
        CHECK(ks::logs::test::well_formed(ks::logs::test::read_lines(log), "ks-ui"));
    }

    SECTION("without it") {
        SessionOptions options = with_probe();
        std::erase(options.supervisor, "--ui");
        const Session session{options};
        CHECK(answers(session));
        std::this_thread::sleep_for(Milliseconds{500});
        CHECK(probe.events().empty());
        CHECK(started_uis(session.kool_spin_log()).empty());
        CHECK_FALSE(std::filesystem::exists(session.folder() / "ks-ui.log"));
    }
}

TEST_CASE("UI process: only one attaches", "[ui]") {
    const ProbeFolder probe{"attach-on-cue"};

    SECTION("the supervisor's own") {
        const Session session{with_probe()};
        const pid_t own = probe.wait_for("started");
        Client client = joined(session);
        CHECK(error_of(ask(client, msg::AttachUi{})) == refusal(own));
        probe.cue();
        CHECK(probe.wait_for("attached") == own);
        CHECK(error_of(ask(client, msg::AttachUi{})) == refusal(own));
        // It's a client like any other apart from that.
        CHECK(holds<msg::Pong>(ask(client, msg::Ping{})));
    }

    SECTION("one started by hand") {
        const Session session{SessionOptions{}};
        Client second = joined(session, "second");
        {
            Client first = joined(session, "first");
            CHECK(holds<msg::UiAttached>(ask(first, msg::AttachUi{})));
            CHECK(error_of(ask(second, msg::AttachUi{})) == refusal(::getpid()));
        }
        // The first has hung up: its place is free as soon as the supervisor
        // has noticed.
        CHECK(eventually([&] { return holds<msg::UiAttached>(ask(second, msg::AttachUi{})); }));
    }
}

TEST_CASE("UI process: what is on the decks", "[ui]") {
    const Files files;
    const std::filesystem::path a = write_constant(files.path(), "a.wav", 60);
    const std::filesystem::path b = write_constant(files.path(), "b.wav", 60);
    const std::filesystem::path text = files.path() / "text.wav";
    std::ofstream{text} << "this isn't audio\n";

    SECTION("loads, unloads, and restarts") {
        SessionOptions options;
        options.supervisor = kOneWindow;
        const Session session{options};
        Client watcher = joined(session, "watcher");
        Client loader = joined(session, "loader");
        CHECK(ask_files(watcher) == msg::DeckFiles{});

        msg::DeckFiles expected;
        expected.decks[0] = {.track_id = load_track(loader, 0, a), .path = a};
        CHECK(next_files(watcher) == expected);
        expected.decks[3] = {.track_id = load_track(loader, 3, a), .path = a};
        CHECK(next_files(watcher) == expected);
        expected.decks[0] = {.track_id = load_track(loader, 0, b), .path = b};
        CHECK(next_files(watcher) == expected);

        // A refused load changes nothing: the next change is the unload.
        CHECK(error_of(load(loader, 0, text)).has_value());
        CHECK(holds<msg::DeckUnloaded>(ask(loader, msg::UnloadDeck{.deck = 3})));
        expected.decks[3] = {};
        CHECK(next_files(watcher) == expected);

        // A new engine has the same tracks.
        const auto [first, when] = ks::engine_restart::test::kill_engine(session);
        static_cast<void>(when);
        REQUIRE(session.engine_replaced(first, kLong));
        CHECK(ask_files(watcher) == expected);
        REQUIRE(eventually([&] {
            const auto deck = watcher.state.deck(0);
            return deck && deck->track_id == expected.decks[0].track_id;
        }));

        // The third end in the window makes a clean start.
        const pid_t second = ks::engine_restart::test::kill_engine(session).first;
        REQUIRE(session.engine_replaced(second, kLong));
        REQUIRE(eventually(
            [&] { return says(session.kool_spin_log(), "restarting ks-engine (restart 2)"); }));
        REQUIRE(eventually([&] { return is_loaded(load(loader, 1, a)); }));
        CHECK(next_files(watcher).value_or(msg::DeckFiles{}).decks[1].path == a);
        const pid_t third = ks::engine_restart::test::kill_engine(session).first;
        REQUIRE(session.engine_replaced(third, kLong));
        CHECK(next_files(watcher) == msg::DeckFiles{});
        CHECK(ask_files(watcher) == msg::DeckFiles{});
    }

    SECTION("a restored session") {
        const Files state;
        SessionOptions options;
        options.supervisor = {"--state-dir", state.path().string()};
        {
            Session session{options};
            Client loader = joined(session, "loader");
            static_cast<void>(load_track(loader, 2, b));
            REQUIRE(eventually([&] {
                const auto deck = loader.state.deck(2);
                return deck && ks::engine_restart::test::loaded(*deck);
            }));
            CHECK(holds<msg::Done>(ask(loader, msg::Stop{})));
            CHECK(session.process().wait(kLong) == 0);
        }
        const Session session{options};
        Client watcher = joined(session, "watcher");
        const msg::DeckFiles restored = ask_files(watcher);
        CHECK(restored.decks[2].path == b);
        CHECK(restored.decks[2].track_id != 0);
        CHECK(restored.decks[0] == msg::DeckFile{});
    }
}

TEST_CASE("UI process: the crash-loop guard", "[ui]") {
    const ProbeFolder probe;
    const Files files;

    SECTION("three ends in the window") {
        const std::filesystem::path tone = write_constant(files.path(), "tone.wav", 600);
        const auto playing = start_playing(tone, with_probe(kOneWindow));
        const Session& session = playing->session;
        playing->play(0);
        REQUIRE(playing_deck(playing->client.state, 0).has_value());
        const pid_t engine = session.engine();

        const pid_t first = probe.wait_for("attached", 1);
        ProbeFolder::kill(first);
        const pid_t second = probe.wait_for("attached", 2);
        CHECK(second != first);
        ProbeFolder::kill(second);
        const pid_t third = probe.wait_for("attached", 3);
        ProbeFolder::kill(third);
        wait_until_given_up(session);
        CHECK(started_uis(session.kool_spin_log()) == std::vector<pid_t>{first, second, third});
        CHECK(says(session.kool_spin_log(), "ks-ui was killed by signal 9"));
        CHECK(session.stderr_text().contains(kGaveUp));

        // The music plays on, everything else works, and no fourth comes.
        const auto before = require(playing_deck(playing->client.state, 0));
        CHECK(playing_deck(playing->client.state, 0,
                           ks::engine_restart::test::real_of(before.position) + (0.5 * kRate))
                  .has_value());
        CHECK(session.engine() == engine);
        CHECK(ks::ks_play::test::run_play(session.dir(), {"status"}).status == 0);
        CHECK(probe.started().size() == 3);
    }

    SECTION("ends that are further apart") {
        const Session session{with_probe({"--crash-window", "1"})};
        for (std::size_t n = 1; n <= 5; ++n) {
            const pid_t pid = probe.wait_for("attached", n);
            std::this_thread::sleep_for(Milliseconds{5});
            ProbeFolder::kill(pid);
        }
        static_cast<void>(probe.wait_for("attached", 6));
        CHECK_FALSE(says(session.kool_spin_log(), kGaveUp));
    }
}

TEST_CASE("UI process: a launch without a window", "[ui]") {
    const Files files;
    const std::filesystem::path tone = write_constant(files.path(), "tone.wav", 600);

    SECTION("with nothing playing") {
        const ProbeFolder probe{"exit"};
        SessionOptions options = with_probe(kOneWindow);
        options.wait_for_socket = false;
        Session session{options};
        CHECK(session.process().wait(kLong) == 1);
        CHECK(session.stderr_text().contains("ks-ui"));
        CHECK(probe.started().size() == 3);
        CHECK(eventually([&] { return session.engine() == 0; }));
    }

    SECTION("with a deck playing") {
        const ProbeFolder probe{"exit-on-cue"};
        const auto playing = start_playing(tone, with_probe(kOneWindow));
        playing->play(0);
        REQUIRE(playing_deck(playing->client.state, 0).has_value());
        probe.cue();
        wait_until_given_up(playing->session);
        std::this_thread::sleep_for(Milliseconds{500});
        CHECK(playing->session.process().running());
        CHECK(playing_deck(playing->client.state, 0).has_value());
    }

    SECTION("after there was one") {
        const ProbeFolder probe;
        Session session{with_probe(kOneWindow)};
        ProbeFolder::kill(probe.wait_for("attached", 1));
        probe.set_mode("exit");
        // One of these may be a normal one still, which needs a push.
        if (probe.all("attached").size() > 1) {
            ProbeFolder::kill(probe.wait_for("attached", 2));
        }
        const bool gave_up = eventually(
            [&] {
                const std::vector<pid_t> attached = probe.all("attached");
                if (attached.size() > 1 && !ended(attached.back())) {
                    ::kill(attached.back(), SIGKILL);
                }
                return says(session.kool_spin_log(), kGaveUp);
            },
            kLong);
        CHECK(gave_up);
        std::this_thread::sleep_for(Milliseconds{500});
        CHECK(session.process().running());
        CHECK(answers(session));
    }
}

TEST_CASE("UI process: hangs", "[ui]") {
    SECTION("one that stops answering is replaced") {
        const ProbeFolder probe{"no-pong"};
        const Session session{with_probe({"--ui-hang-timeout", "1000"})};
        const pid_t hung = probe.wait_for("ping");
        probe.set_mode("normal");
        const pid_t next = probe.wait_for("pong");
        CHECK(next != hung);
        CHECK(ended(hung));
        CHECK(says(session.kool_spin_log(), "ks-ui was killed by signal 9"));
        CHECK(probe.started() == std::vector<pid_t>{hung, next});
    }

    SECTION("one that never attaches is replaced") {
        const ProbeFolder probe{"never-attach"};
        const Session session{with_probe({"--ui-start-timeout", "1000"})};
        const pid_t stuck = probe.wait_for("started");
        probe.set_mode("normal");
        const pid_t next = probe.wait_for("attached");
        CHECK(next != stuck);
        CHECK(ended(stuck));
        CHECK(probe.started() == std::vector<pid_t>{stuck, next});
    }

    SECTION("one that answers late is left alone") {
        const ProbeFolder probe{"late-pong"};
        const Session session{with_probe()};
        const pid_t pid = probe.wait_for("pong", 3);
        CHECK(probe.started() == std::vector<pid_t>{pid});
        // No second ping while one is unanswered: they take turns.
        std::string order;
        for (const std::string& event : probe.events()) {
            if (event.ends_with(" ping") || event.ends_with(" pong")) {
                order += event.ends_with(" ping") ? 'i' : 'o';
            }
        }
        CHECK(order.starts_with("ioioio"));
    }

    SECTION("one started by hand is never pinged") {
        SessionOptions options;
        options.supervisor = {"--ui-hang-timeout", "300", "--ui-start-timeout", "300"};
        const Session session{options};
        Client by_hand = joined(session, "by hand");
        REQUIRE(holds<msg::UiAttached>(ask(by_hand, msg::AttachUi{})));
        // Longer than a ping's interval and both timeouts.
        std::this_thread::sleep_for(Milliseconds{2'500});
        const auto received = by_hand.connection.receive();
        REQUIRE(received.has_value());
        CHECK_FALSE(received->has_value());
        CHECK(holds<msg::Pong>(ask(by_hand, msg::Ping{})));
    }
}

TEST_CASE("UI process: a supervisor that didn't run", "[ui]") {
    // Long enough to answer in once the supervisor runs again.
    const ProbeFolder probe{"pong-on-cue"};
    Session session{with_probe({"--ui-hang-timeout", "6000"})};
    const pid_t pid = probe.wait_for("ping");

    session.process().signal(SIGSTOP);
    std::this_thread::sleep_for(Milliseconds{7'000});
    session.process().signal(SIGCONT);
    // It has looked at its UI since then.
    REQUIRE(answers(session));
    REQUIRE(answers(session));
    CHECK_FALSE(ended(pid));
    probe.cue();
    CHECK(probe.wait_for("pong", 2) == pid);
    CHECK(probe.started() == std::vector<pid_t>{pid});
}

TEST_CASE("UI process: a second launch", "[ui]") {
    const Files scratch;
    const auto with_token = [] {
        // NOLINTNEXTLINE(concurrency-mt-unsafe): there's no other thread
        REQUIRE(::setenv("XDG_ACTIVATION_TOKEN", "token-42", 1) == 0);
    };

    SECTION("the window comes to the front") {
        const ProbeFolder probe;
        const Session session{with_probe()};
        const pid_t pid = probe.wait_for("attached");
        with_token();
        Launch launch{scratch.path(), second_launch(session.dir())};
        CHECK(launch.process().wait(kLong) == 0);
        CHECK(probe.all("show token-42") == std::vector<pid_t>{pid});
        CHECK(probe.started() == std::vector<pid_t>{pid});
    }

    SECTION("while the UI is still starting") {
        const ProbeFolder probe{"attach-on-cue"};
        const Session session{with_probe()};
        static_cast<void>(probe.wait_for("started"));
        Launch launch{scratch.path(), second_launch(session.dir())};
        CHECK_FALSE(launch.process().wait(Milliseconds{500}).has_value());
        probe.cue();
        CHECK(launch.process().wait(kLong) == 0);
        CHECK(probe.started().size() == 1);
    }

    SECTION("a UI started by hand") {
        const ProbeFolder probe;
        const Session session{SessionOptions{}};
        Client by_hand = joined(session, "by hand");
        REQUIRE(holds<msg::UiAttached>(ask(by_hand, msg::AttachUi{})));
        with_token();
        Launch launch{scratch.path(), second_launch(session.dir())};
        std::optional<Received> show;
        REQUIRE(eventually(
            [&] {
                show = ks::processes::test::receive(by_hand.connection);
                return show.has_value();
            },
            kLong));
        CHECK(body_of<msg::ShowUi>(show).token == "token-42");
        const std::uint32_t id = show ? show->message.request_id : 0;
        CHECK(ks::processes::test::send(by_hand.connection,
                                        {.request_id = id, .body = msg::UiShown{}}));
        CHECK(launch.process().wait(kLong) == 0);
        CHECK(probe.started().empty());
    }

    SECTION("with no UI") {
        const ProbeFolder probe;
        SessionOptions options = with_probe(kOneWindow);
        std::erase(options.supervisor, "--ui");
        const Session session{options};
        REQUIRE(answers(session));
        Launch launch{scratch.path(), second_launch(session.dir())};
        CHECK(launch.process().wait(kLong) == 0);
        // It's the supervisor's own from then on.
        ProbeFolder::kill(probe.wait_for("attached", 1));
        static_cast<void>(probe.wait_for("attached", 2));
    }

    SECTION("after the supervisor has given up") {
        const ProbeFolder probe;
        const Session session{with_probe(kOneWindow)};
        for (std::size_t n = 1; n <= 3; ++n) {
            ProbeFolder::kill(probe.wait_for("attached", n));
        }
        wait_until_given_up(session);
        Launch launch{scratch.path(), second_launch(session.dir())};
        CHECK(launch.process().wait(kLong) == 0);
        // The earlier ends are forgotten.
        ProbeFolder::kill(probe.wait_for("attached", 4));
        static_cast<void>(probe.wait_for("attached", 5));

        // And one that can't start says so.
        probe.set_mode("exit");
        ProbeFolder::kill(probe.wait_for("attached", 5));
        REQUIRE(eventually([&] { return probe.started().size() >= 6; }, kLong));
        REQUIRE(eventually(
            [&] {
                std::size_t times = 0;
                for (const std::string& line :
                     ks::logs::test::read_lines(session.kool_spin_log())) {
                    times += line.contains(kGaveUp) ? 1U : 0U;
                }
                return times == 2;
            },
            kLong));
        Launch failing{scratch.path(), second_launch(session.dir())};
        CHECK(failing.process().wait(kLong) == 1);
        CHECK(failing.err().contains("ks-ui"));
        CHECK(answers(session));
    }

    SECTION("other options have no effect") {
        const ProbeFolder probe;
        const Session session{with_probe()};
        static_cast<void>(probe.wait_for("attached"));
        std::vector<std::string> args = second_launch(session.dir());
        args.insert(args.end(), {"--track-memory", "100"});
        Launch launch{scratch.path(), args};
        CHECK(launch.process().wait(kLong) == 0);
        CHECK(launch.err().contains("--track-memory"));
        CHECK(launch.err().contains("no effect"));
    }

    SECTION("without --ui") {
        const Session session{SessionOptions{}};
        Launch launch{scratch.path(), {"--runtime-dir", session.dir().string()}};
        CHECK(launch.process().wait(kLong) == 1);
        CHECK(launch.err().contains("another supervisor is running"));
    }
}

TEST_CASE("UI process: stopping", "[ui]") {
    const auto stop = [&](Session& session) {
        SECTION("a client asks") {
            Client client = joined(session);
            CHECK(holds<msg::Done>(ask(client, msg::Stop{})));
        }
        SECTION("SIGTERM") {
            session.process().signal(SIGTERM);
        }
    };

    SECTION("the UI is told") {
        const ProbeFolder probe;
        Session session{with_probe()};
        const pid_t pid = probe.wait_for("attached");
        stop(session);
        CHECK(session.process().wait(kLong) == 0);
        CHECK(probe.all("stop") == std::vector<pid_t>{pid});
        CHECK(ended(pid));
        CHECK(probe.started().size() == 1);
        CHECK(session.engine() == 0);
    }

    SECTION("one that doesn't listen is killed") {
        const ProbeFolder probe{"ignore-stop"};
        Session session{with_probe()};
        const pid_t pid = probe.wait_for("attached");
        stop(session);
        CHECK(session.process().wait(kLong) == 0);
        CHECK(ended(pid));
        CHECK(probe.started().size() == 1);
    }

    SECTION("one that hasn't attached gets SIGTERM") {
        const ProbeFolder probe{"never-attach"};
        Session session{with_probe()};
        const pid_t pid = probe.wait_for("started");
        stop(session);
        CHECK(session.process().wait(kLong) == 0);
        CHECK(ended(pid));
        CHECK(probe.all("sigterm") == std::vector<pid_t>{pid});
    }

    SECTION("one started by hand is told too") {
        Session session{SessionOptions{}};
        Client by_hand = joined(session, "by hand");
        REQUIRE(holds<msg::UiAttached>(ask(by_hand, msg::AttachUi{})));
        session.process().signal(SIGTERM);
        const std::optional<Received> told = ks::processes::test::receive(by_hand.connection);
        CHECK(holds<msg::Stop>(told));
        // It never answers, and kool_spin doesn't wait for it.
        CHECK(session.process().wait(kLong) == 0);
    }
}
