// SPDX-License-Identifier: GPL-3.0-or-later
// Acceptance tests for specs/ui-process/spec.md: the real window, offscreen
// and in this process, with a real kool_spin (requirements 18 to 27).

#include <ks/ipc/command.h>
#include <ks/ipc/messages.h>
#include <ks/ipc/state.h>
#include <ks/ui/run.h>

#include "fake_supervisor.h"
#include "ui_support.h"
#include "window_support.h"
#include <catch2/catch_test_macros.hpp>

#include <QCoreApplication>
#include <QGuiApplication>
#include <QObject>
#include <QTimer>
#include <QWindow>
#include <Qt>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <csignal>
#include <filesystem>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <variant>

namespace {

using namespace ks::ui_process::test;
using ks::engine_restart::test::load;
using ks::engine_restart::test::start_playing;
using ks::engine_restart::test::write_constant;
using ks::ipc::Message;

/// Waits until `window` is attached to a session.
void wait_until_connected(Window& window) {
    REQUIRE(window.until([&] { return window.text("sessionLine").empty(); }));
    REQUIRE(window.until([&] { return window.enabled("deck1Load"); }));
}

/// True if deck `deck` of `playing`'s engine plays, or doesn't.
bool engine_plays(const Playing& playing, std::size_t deck, bool on) {
    return eventually([&] {
        const auto state = playing.client.state.deck(deck);
        return state && ks::engine_restart::test::playing(*state) == on;
    });
}

/// True in the test that wants main_entry()'s window closed.
std::atomic<bool>& closing() {
    static std::atomic<bool> wanted{false};
    return wanted;
}

/// Closes the program's window once it shows a session, as a user would. Qt
/// calls it whenever an application is created, main_entry()'s included.
void close_when_connected() {
    if (!closing()) {
        return;
    }
    // The application, its parent, deletes it.
    QTimer* const timer = std::make_unique<QTimer>(QCoreApplication::instance()).release();
    QObject::connect(timer, &QTimer::timeout, timer, [] {
        for (QWindow* const window : QGuiApplication::topLevelWindows()) {
            auto* const quick = qobject_cast<QQuickWindow*>(window);
            if (quick == nullptr || !quick->isExposed()) {
                continue;
            }
            const QQuickItem* const load =
                find_item(quick->contentItem(), QStringLiteral("deck1Load"));
            if (load != nullptr && load->isEnabled()) {
                quick->close();
            }
        }
    });
    timer->start(std::chrono::milliseconds{10});
}

} // namespace

TEST_CASE("UI window: follows the engine", "[ui]") {
    const Files files;
    const auto playing = start_playing(write_constant(files.path(), "a tone.wav", 600));
    playing->play(0);
    REQUIRE(engine_plays(*playing, 0, true));

    Window window{playing->session.dir()};
    REQUIRE(window.says("deck1Name", "a tone.wav"));
    REQUIRE(window.says("deck1State", "playing"));
    CHECK(window.says("deck1Length", "10:00.0"));
    CHECK(window.says("deck1Rate", "+0.0 %"));
    CHECK(window.says("deck2Name", "empty"));
    CHECK(window.says("outputText", "Output: playing, 44100 Hz"));
    CHECK(window.says("sessionLine", ""));
    const std::string position = window.text("deck1Position");
    CHECK(window.until([&] { return window.text("deck1Position") != position; }));
    CHECK(std::ranges::any_of(window.log(), [](const std::string& line) {
        return line.starts_with("showing deck 1: playing ") && line.contains("/a tone.wav at ");
    }));

    playing->play(0, false);
    CHECK(window.says("deck1State", "paused"));
    playing->send(ks::ipc::CommandType::SetRate, 0, 1.02);
    CHECK(window.says("deck1Rate", "+2.0 %"));
    CHECK(holds<msg::DeckUnloaded>(ask(playing->client, msg::UnloadDeck{.deck = 0})));
    CHECK(window.says("deck1Name", "empty"));
    CHECK(window.says("deck1State", ""));
    CHECK(window.finished() == 0);
}

TEST_CASE("UI window: its controls", "[ui]") {
    const Files files;
    const std::filesystem::path tone = write_constant(files.path(), "tone.wav", 600);
    const Session session;
    Window window{session.dir()};
    wait_until_connected(window);
    CHECK_FALSE(window.enabled("deck2Play"));

    window.fill("deck2Path", tone);
    window.click("deck2Load");
    CHECK(window.says("deck2Name", "tone.wav"));
    CHECK(window.says("deck2State", "paused"));
    CHECK(window.says("deck1Name", "empty"));
    window.click("deck2Play");
    CHECK(window.says("deck2State", "playing"));
    window.click("deck2Play");
    CHECK(window.says("deck2State", "paused"));

    // The supervisor's own words, as another client gets them.
    const std::filesystem::path missing = files.path() / "missing.wav";
    Client client = joined(session);
    const std::optional<msg::Error> reason = error_of(load(client, 2, missing));
    REQUIRE(reason.has_value());
    window.fill("deck3Path", missing);
    window.click("deck3Load");
    CHECK(
        window.says("sessionLine", "Can't load on deck 3: " + reason.value_or(msg::Error{}).text));
    CHECK(window.says("deck3Name", "empty"));
    window.fill("deck3Path", tone);
    window.click("deck3Load");
    CHECK(window.says("deck3Name", "tone.wav"));
    CHECK(window.says("sessionLine", ""));
}

TEST_CASE("UI window: answers from its main thread", "[ui]") {
    FakeSupervisor supervisor;
    Window window{supervisor.dir()};
    // Nothing runs the window's event loop here, so all this is the other
    // thread's work (requirement 20).
    REQUIRE(supervisor.welcome());
    const Message attach = supervisor.receive();
    REQUIRE(std::holds_alternative<msg::AttachUi>(attach.body));
    supervisor.send(attach.request_id, msg::UiAttached{});
    // Unavailable would make it ask again for 5 s.
    const Message ring = supervisor.receive();
    REQUIRE(std::holds_alternative<msg::OpenRing>(ring.body));
    supervisor.send(ring.request_id,
                    msg::Error{.code = ks::ipc::ErrorCode::NotSupported, .text = "no rings here"});
    const Message watch = supervisor.receive();
    REQUIRE(std::holds_alternative<msg::WatchDecks>(watch.body));
    supervisor.send(watch.request_id, msg::DeckFiles{});

    // As long as the main thread is busy, there's no answer (requirement 21).
    supervisor.send(77, msg::Ping{});
    CHECK_FALSE(supervisor.hears(Milliseconds{300}));
    REQUIRE(window.until([&] { return supervisor.hears(Milliseconds{0}); }));
    CHECK(supervisor.receive() == Message{.request_id = 77, .body = msg::Pong{}});
    CHECK(window.enabled("deck1Load"));

    // A window that isn't drawn answers too.
    window.window().hide();
    window.pump(Milliseconds{50});
    supervisor.send(78, msg::Ping{});
    REQUIRE(window.until([&] { return supervisor.hears(Milliseconds{0}); }));
    CHECK(supervisor.receive() == Message{.request_id = 78, .body = msg::Pong{}});

    // Asked for, it comes back (requirement 13).
    supervisor.send(79, msg::ShowUi{.token = "token"});
    REQUIRE(window.until([&] { return supervisor.hears(Milliseconds{0}); }));
    CHECK(supervisor.receive() == Message{.request_id = 79, .body = msg::UiShown{}});
    CHECK(window.window().isVisible());

    CHECK(window.finished() == 0);
    supervisor.send(80, msg::Stop{});
    REQUIRE(window.until([&] { return window.finished() > 0; }));
    CHECK(supervisor.receive() == Message{.request_id = 80, .body = msg::Done{}});
}

TEST_CASE("UI window: closing it ends the session", "[ui]") {
    const Files files;
    const std::filesystem::path tone = write_constant(files.path(), "tone.wav", 600);

    SECTION("while music plays") {
        const auto playing = start_playing(tone);
        playing->play(0);
        Window window{playing->session.dir()};
        REQUIRE(window.says("deck1State", "playing"));

        // Three ways to keep playing: the button, Escape, and the default.
        window.close();
        window.click("closeKeep");
        REQUIRE(window.until([&] { return !window.visible("closeKeep"); }));
        for (const Qt::Key key : {Qt::Key_Escape, Qt::Key_Return}) {
            CAPTURE(static_cast<int>(key));
            window.close();
            REQUIRE(window.until([&] { return window.visible("closeKeep"); }));
            window.pump(Milliseconds{300});
            window.press(key);
            REQUIRE(window.until([&] { return !window.visible("closeKeep"); }));
        }
        window.pump(Milliseconds{300});
        CHECK(window.window().isVisible());
        CHECK(window.finished() == 0);
        CHECK(playing->session.process().running());
        CHECK(engine_plays(*playing, 0, true));

        window.close();
        window.click("closeStop");
        CHECK(window.until([&] { return window.finished() > 0; }));
        CHECK_FALSE(window.window().isVisible());
        CHECK(playing->session.process().wait(kLong) == 0);
        // Losing the connection isn't a second end.
        window.pump(Milliseconds{300});
        CHECK(window.finished() == 1);
    }

    SECTION("with nothing playing") {
        const auto paused = start_playing(tone);
        Arguments arguments{{"--runtime-dir", paused->session.dir().string()}};
        closing() = true;
        qAddPreRoutine(close_when_connected);
        std::ostringstream out;
        std::ostringstream err;
        const int status = ks::ui::main_entry(arguments.argc(), arguments.argv(), out, err);
        closing() = false;
        CAPTURE(err.str());
        CHECK(status == ks::ui::kExitOk);
        CHECK(paused->session.process().wait(kLong) == 0);
    }

    SECTION("without a supervisor") {
        const auto playing = start_playing(tone);
        playing->play(0);
        Window window{playing->session.dir()};
        REQUIRE(window.says("deck1State", "playing"));
        const pid_t engine = playing->session.engine();
        playing->session.process().signal(SIGKILL);
        REQUIRE(window.until([&] { return !window.enabled("deck1Load"); }));

        window.close();
        window.click("closeStop");
        CHECK(window.until([&] { return window.finished() > 0; }));
        CHECK(engine_plays(*playing, 0, false));
        CHECK(playing->session.engine() == engine);
    }
}
