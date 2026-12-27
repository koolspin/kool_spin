// SPDX-License-Identifier: GPL-3.0-or-later
// Acceptance tests for specs/ui-process/spec.md: what ks::client gains
// (requirement 22). For the events, the test plays the supervisor, so that it
// decides what arrives when.

#include <ks/client/command.h>
#include <ks/client/controls.h>
#include <ks/client/session.h>
#include <ks/client/snapshot.h>
#include <ks/ipc/messages.h>
#include <ks/ipc/seqlock.h>
#include <ks/ipc/state.h>

#include "fake_supervisor.h"
#include "ui_support.h"
#include <catch2/catch_test_macros.hpp>
#include <poll.h>

#include <atomic>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <tuple>
#include <utility>
#include <variant>

namespace {

namespace client = ks::client;
namespace msg = ks::ipc::msg;
using namespace ks::ui_process::test;
using ks::ipc::Message;

/// The fake supervisor, with a session connected to it.
class Supervised : public FakeSupervisor {
public:
    Supervised() {
        // connect() waits for the Welcome, so it needs a thread of its own.
        client::Result<client::Session> connected = std::unexpected{client::Error{}};
        std::thread connecting{[&] { connected = client::Session::connect("ui", dir()); }};
        const bool welcomed = welcome();
        connecting.join();
        REQUIRE(welcomed);
        REQUIRE(connected.has_value());
        session_ = std::make_unique<client::Session>(std::move(*connected));
    }

    [[nodiscard]] client::Session& session() noexcept { return *session_; }

private:
    std::unique_ptr<client::Session> session_;
};

/// The next event of `session`, which must come.
Message next(client::Session& session) {
    client::Result<Message> event = session.next_event(kLong);
    CAPTURE(event ? std::string{} : event.error().text);
    REQUIRE(event.has_value());
    return std::move(*event);
}

/// A request ID, which must be there.
std::uint32_t id_of(const client::Result<std::uint32_t>& started) {
    REQUIRE(started.has_value());
    return started.value_or(0);
}

/// Publishes `value` in `lock`, as the engine would.
template <typename T>
void publish(ks::ipc::Seqlock<T>& lock, const T& value) {
    ks::ipc::SeqlockWriter<T> writer{lock};
    writer.write(value);
}

ks::ipc::DeckState deck_at(double position) {
    ks::ipc::DeckState deck{};
    deck.heartbeat = 1;
    deck.position = std::bit_cast<std::uint64_t>(position);
    return deck;
}

} // namespace

TEST_CASE("Client: events", "[client]") {
    SECTION("what the supervisor sends during a load comes before its answer") {
        Supervised supervisor;
        client::Session& session = supervisor.session();
        REQUIRE(session.socket() >= 0);
        const client::Result<Message> none = session.next_event();
        REQUIRE_FALSE(none.has_value());
        CHECK(none.error().kind == client::ErrorKind::Timeout);

        const std::uint32_t attach = id_of(session.start_attach_ui());
        CHECK(supervisor.receive() == Message{.request_id = attach, .body = msg::AttachUi{}});
        supervisor.send(attach, msg::UiAttached{});
        CHECK(next(session) == Message{.request_id = attach, .body = msg::UiAttached{}});

        const std::uint32_t watch = id_of(session.start_watch_decks());
        CHECK(supervisor.receive() == Message{.request_id = watch, .body = msg::WatchDecks{}});
        const std::uint32_t load = id_of(session.start_load(2, "/a.wav"));
        CHECK(supervisor.receive() ==
              Message{.request_id = load, .body = msg::LoadFile{.deck = 2, .path = "/a.wav"}});

        supervisor.send(watch, msg::DeckFiles{});
        supervisor.send(77, msg::Ping{});
        msg::DeckFiles files;
        files.decks[2] = {.track_id = 5, .path = "/a.wav"};
        supervisor.send(0, files);
        supervisor.send(78, msg::ShowUi{.token = "token"});

        // It can be waited for from outside.
        pollfd ready{.fd = session.socket(), .events = POLLIN, .revents = 0};
        CHECK(::poll(&ready, 1, 30'000) == 1);
        CHECK(next(session) == Message{.request_id = watch, .body = msg::DeckFiles{}});
        CHECK(next(session) == Message{.request_id = 77, .body = msg::Ping{}});
        REQUIRE(session.answer_ping(77).has_value());
        CHECK(supervisor.receive() == Message{.request_id = 77, .body = msg::Pong{}});
        CHECK(next(session) == Message{.request_id = 0, .body = files});
        CHECK(next(session) == Message{.request_id = 78, .body = msg::ShowUi{.token = "token"}});
        REQUIRE(session.answer_show(78).has_value());
        CHECK(supervisor.receive() == Message{.request_id = 78, .body = msg::UiShown{}});

        const msg::FileLoaded loaded{
            .track_id = 5, .sample_rate = 44'100, .estimated_frames = 1'000};
        supervisor.send(load, loaded);
        CHECK(next(session) == Message{.request_id = load, .body = loaded});
        const msg::DecodeEnded ended{
            .track_id = 5, .frames = 1'000, .status = ks::ipc::TrackStatus::Complete};
        supervisor.send(0, ended);
        CHECK(next(session) == Message{.request_id = 0, .body = ended});
    }

    SECTION("refusals, unloading, and stopping") {
        Supervised supervisor;
        client::Session& session = supervisor.session();
        const std::uint32_t load = id_of(session.start_load(0, "/b.wav"));
        static_cast<void>(supervisor.receive());
        const msg::Error refused{.code = ks::ipc::ErrorCode::Refused, .text = "no such file"};
        supervisor.send(load, refused);
        CHECK(next(session) == Message{.request_id = load, .body = refused});

        const std::uint32_t unload = id_of(session.start_unload(3));
        CHECK(supervisor.receive() ==
              Message{.request_id = unload, .body = msg::UnloadDeck{.deck = 3}});
        supervisor.send(unload, msg::DeckUnloaded{});
        CHECK(next(session) == Message{.request_id = unload, .body = msg::DeckUnloaded{}});

        supervisor.send(80, msg::Stop{});
        CHECK(next(session) == Message{.request_id = 80, .body = msg::Stop{}});
        REQUIRE(session.answer_stop(80).has_value());
        CHECK(supervisor.receive() == Message{.request_id = 80, .body = msg::Done{}});

        const std::uint32_t stop = id_of(session.start_stop());
        CHECK(supervisor.receive() == Message{.request_id = stop, .body = msg::Stop{}});
        // What came before the end is still there after it.
        supervisor.send(stop, msg::Done{});
        supervisor.die();
        CHECK(next(session) == Message{.request_id = stop, .body = msg::Done{}});
        const client::Result<Message> closed = session.next_event(kLong);
        REQUIRE_FALSE(closed.has_value());
        CHECK(closed.error().kind == client::ErrorKind::Closed);
        CHECK(session.socket() == -1);
        CHECK_FALSE(session.connected());
        CHECK_FALSE(session.start_load(0, "/b.wav").has_value());
    }

    SECTION("an event that arrives during a blocking call isn't lost") {
        Supervised supervisor;
        client::Session& session = supervisor.session();
        const std::uint32_t attach = id_of(session.start_attach_ui());
        static_cast<void>(supervisor.receive());
        supervisor.send(attach, msg::UiAttached{});
        supervisor.send(90, msg::Ping{});
        // The Ping's answer never comes, and by then both have arrived.
        CHECK_FALSE(session.ping(Milliseconds{200}).has_value());
        CHECK(next(session) == Message{.request_id = attach, .body = msg::UiAttached{}});
        CHECK(next(session) == Message{.request_id = 90, .body = msg::Ping{}});
    }

    SECTION("the ring and the state work on another thread, and outlive the session") {
        const Files files;
        const std::filesystem::path tone =
            ks::engine_restart::test::write_constant(files.path(), "tone.wav", 60);
        const Session kool_spin;
        client::Result<client::Session> connected = client::Session::connect("ui", kool_spin.dir());
        REQUIRE(connected.has_value());
        client::Session& session = *connected;
        REQUIRE(session.open_ring().has_value());
        client::Result<client::Controls> taken = session.take_controls();
        REQUIRE(taken.has_value());
        client::Controls& controls = *taken;
        CHECK(controls.has_ring());
        CHECK(session.send(client::set_playing(0, true)).error().kind == client::ErrorKind::NoRing);
        CHECK(session.snapshot().error().kind == client::ErrorKind::Closed);
        CHECK_FALSE(session.take_controls().has_value());
        REQUIRE(session.load_file(0, tone).has_value());

        // One thread waits for events, and the other plays and pauses.
        std::atomic<bool> done{false};
        std::thread waiting{[&] {
            while (!done) {
                std::ignore = session.next_event(Milliseconds{10});
            }
        }};
        client::Snapshot snapshot;
        const auto plays = [&](bool on) {
            return eventually([&] {
                static_cast<void>(controls.read(snapshot));
                return snapshot.decks[0].playing == on;
            });
        };
        const bool sent = controls.send(client::set_playing(0, true)).has_value();
        const bool played = plays(true);
        done = true;
        waiting.join();
        CHECK(sent);
        CHECK(played);

        // The supervisor drops the ring of a client that hangs up, so this
        // shows only that nothing was unmapped: the state goes on.
        session.close();
        const std::uint64_t before = snapshot.engine.heartbeat;
        CHECK(eventually([&] {
            static_cast<void>(controls.read(snapshot));
            return snapshot.engine.heartbeat > before;
        }));
        CHECK(controls.send(client::set_playing(0, false)).has_value());
    }

    SECTION("without a ring") {
        Supervised supervisor;
        client::Result<client::Controls> controls = supervisor.session().take_controls();
        REQUIRE(controls.has_value());
        CHECK_FALSE(controls->has_ring());
        const auto sent = controls->send(client::set_playing(0, true));
        REQUIRE_FALSE(sent.has_value());
        CHECK(sent.error().kind == client::ErrorKind::NoRing);
    }

    SECTION("a block that's being written keeps its last value") {
        const auto state = std::make_unique<ks::ipc::EngineState>();
        ks::ipc::EngineStatus status{};
        status.heartbeat = 5;
        publish(state->status, status);
        publish(state->mixer, ks::ipc::MixerState{});
        for (auto& deck : state->decks) {
            publish(deck, deck_at(1.0));
        }
        client::Snapshot snapshot;
        REQUIRE(client::read_state(*state, snapshot));
        CHECK(snapshot.engine.heartbeat == 5);
        CHECK(snapshot.decks[1].position == 1.0);

        // A writer that stopped halfway through deck 1: an odd sequence.
        publish(state->decks[0], deck_at(2.0));
        publish(state->decks[1], deck_at(2.0));
        ++state->decks[1].sequence;
        status.heartbeat = 6;
        publish(state->status, status);
        CHECK_FALSE(client::read_state(*state, snapshot));
        CHECK(snapshot.decks[0].position == 2.0);
        CHECK(snapshot.decks[1].position == 1.0);
        CHECK(snapshot.engine.heartbeat == 6);

        // And one that holds nonsense.
        ++state->decks[1].sequence;
        status.heartbeat = 7;
        status.output_state = 99;
        publish(state->status, status);
        CHECK_FALSE(client::read_state(*state, snapshot));
        CHECK(snapshot.decks[1].position == 2.0);
        CHECK(snapshot.engine.heartbeat == 6);
    }
}
