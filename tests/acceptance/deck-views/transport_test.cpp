// SPDX-License-Identifier: GPL-3.0-or-later
// Acceptance tests for specs/deck-views/spec.md requirements 12 to 18 and 22:
// what CUE, PLAY, the tempo, and the nudges send, and where a deck ends up with
// the real engine.

#include <ks/ui_model/transport.h>

#include <ks/client/command.h>
#include <ks/client/controls.h>
#include <ks/client/snapshot.h>
#include <ks/engine/block.h>
#include <ks/engine/engine.h>
#include <ks/engine/render_core.h>
#include <ks/engine/track.h>
#include <ks/ipc/command.h>
#include <ks/ipc/spsc_ring.h>
#include <ks/ipc/state.h>

#include "model_support.h"
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <utility>
#include <vector>

namespace {

using namespace ks::deck_views::test;
using ks::client::DeckInfo;
using ks::client::seek;
using ks::client::set_cue_point;
using ks::client::set_playing;
using ks::client::set_rate;
using ks::ui_model::Commands;
using ks::ui_model::Nudge;
using ks::ui_model::Transport;

/// Not deck 1, so that a target that's always 0 shows.
constexpr std::uint32_t kDeck = 2;

/// A deck's buttons, and an engine that does what it's sent once settle() is
/// called.
class Bench {
public:
    explicit Bench(DeckInfo start = loaded_deck()) : deck{start} { frame(); }

    /// Sends what a button returned, and returns it too.
    Commands send(Commands commands) {
        for (const Command& command : commands) {
            CHECK(command.target == kDeck);
            ++sent_;
            unread_.push_back(command);
        }
        if (!commands.empty()) {
            transport.sent(sent_, now_);
        }
        return commands;
    }

    /// A frame in which the engine has read nothing new.
    void frame(milliseconds later = kFrame) {
        now_ += later;
        transport.update(deck, read_, now_);
    }

    /// The engine reads everything that was sent, and a frame shows it.
    void settle() {
        for (const Command& command : unread_) {
            obey(deck, command);
        }
        unread_.clear();
        read_ = sent_;
        frame();
    }

    /// The deck plays on to `position`.
    void play_to(double position) {
        REQUIRE(deck.playing);
        deck.position = position;
        frame();
    }

    Transport transport{kDeck};
    /// As the engine publishes it.
    DeckInfo deck;

private:
    std::vector<Command> unread_;
    std::uint64_t sent_ = 0;
    std::uint64_t read_ = 0;
    Clock::time_point now_ = kStart;
};

DeckInfo paused_at(double position, double cue) {
    DeckInfo deck = loaded_deck();
    deck.position = position;
    deck.cue = cue;
    return deck;
}

DeckInfo playing_at(double position, double cue) {
    DeckInfo deck = paused_at(position, cue);
    deck.playing = true;
    return deck;
}

/// What going back to `cue` sends.
Commands back_to(double cue) {
    return {set_playing(kDeck, false), seek(kDeck, cue)};
}

} // namespace

TEST_CASE("Transport: cue and play", "[deck-views]") {
    SECTION("PLAY plays, and pauses") {
        Bench bench;
        CHECK(!bench.transport.play_lit());
        CHECK(bench.send(bench.transport.press_play()) == Commands{set_playing(kDeck, true)});
        CHECK(bench.transport.play_lit());
        bench.settle();
        CHECK(bench.transport.play_lit());
        CHECK(bench.send(bench.transport.press_play()) == Commands{set_playing(kDeck, false)});
        CHECK(!bench.transport.play_lit());
    }

    SECTION("PLAY twice, quicker than the engine reads") {
        Bench bench;
        bench.send(bench.transport.press_play());
        bench.frame();
        CHECK(bench.send(bench.transport.press_play()) == Commands{set_playing(kDeck, false)});
        bench.settle();
        CHECK(!bench.deck.playing);
    }

    SECTION("a command that's never read is forgotten after 500 ms") {
        Bench bench;
        bench.send(bench.transport.press_play());
        bench.frame(milliseconds{400});
        CHECK(bench.transport.play_lit());
        bench.frame(milliseconds{200});
        CHECK(!bench.transport.play_lit());
        CHECK(bench.send(bench.transport.press_play()) == Commands{set_playing(kDeck, true)});
    }

    SECTION("CUE while it plays goes back, and stays there") {
        Bench bench{playing_at(90'000.0, 44'100.5)};
        CHECK(!bench.transport.cue_lit());
        CHECK(bench.send(bench.transport.press_cue()) == back_to(44'100.5));
        CHECK(bench.transport.cue_lit());
        CHECK(!bench.transport.play_lit());
        const bool read_first = GENERATE(true, false);
        CAPTURE(read_first);
        if (read_first) {
            bench.settle();
        }
        CHECK(bench.send(bench.transport.release_cue()).empty());
        bench.settle();
        CHECK(!bench.deck.playing);
        CHECK(bench.deck.position == 44'100.5);
        CHECK(bench.transport.cue_lit());
    }

    SECTION("CUE somewhere else sets the cue point there") {
        const double away = GENERATE(-44'000.0, -1.5, 1.5, 250'000.25);
        CAPTURE(away);
        Bench bench{paused_at(44'100.0 + away, 44'100.0)};
        CHECK(!bench.transport.cue_lit());
        CHECK(bench.send(bench.transport.press_cue()) ==
              Commands{set_cue_point(kDeck, 44'100.0 + away)});
        CHECK(bench.transport.cue_lit());
        bench.settle();
        CHECK(bench.send(bench.transport.release_cue()).empty());
        bench.settle();
        CHECK(bench.deck.position == 44'100.0 + away);
        CHECK(bench.deck.cue == 44'100.0 + away);
        CHECK(bench.transport.cue_lit());
    }

    SECTION("CUE at the cue point plays for as long as it's held") {
        const double away = GENERATE(-0.75, 0.0, 0.75);
        CAPTURE(away);
        Bench bench{paused_at(44'100.0 + away, 44'100.0)};
        CHECK(bench.transport.cue_lit());
        CHECK(bench.send(bench.transport.press_cue()) == Commands{set_playing(kDeck, true)});
        bench.settle();
        bench.play_to(60'000.0);
        CHECK(bench.transport.cue_lit());
        CHECK(!bench.transport.play_lit());
        CHECK(bench.send(bench.transport.release_cue()) == back_to(44'100.0));
        CHECK(bench.transport.cue_lit());
        CHECK(!bench.transport.play_lit());
        bench.settle();
        CHECK(bench.deck.position == 44'100.0);
        CHECK(bench.transport.cue_lit());
        // It's let go already.
        CHECK(bench.send(bench.transport.release_cue()).empty());
    }

    SECTION("taps quicker than the engine reads") {
        Bench bench{paused_at(44'100.0, 44'100.0)};
        for (int tap = 0; tap < 3; ++tap) {
            CAPTURE(tap);
            CHECK(bench.send(bench.transport.press_cue()) == Commands{set_playing(kDeck, true)});
            bench.frame();
            CHECK(bench.send(bench.transport.release_cue()) == back_to(44'100.0));
            bench.frame();
        }
        bench.settle();
        CHECK(!bench.deck.playing);
        CHECK(bench.deck.position == 44'100.0);
    }

    SECTION("CUE twice from playing: back, and then a preview") {
        Bench bench{playing_at(90'000.0, 44'100.0)};
        bench.send(bench.transport.press_cue());
        bench.send(bench.transport.release_cue());
        bench.frame();
        CHECK(bench.send(bench.transport.press_cue()) == Commands{set_playing(kDeck, true)});
        CHECK(bench.send(bench.transport.release_cue()) == back_to(44'100.0));
    }

    SECTION("CUE twice somewhere else: the new cue point is the one that counts") {
        Bench bench{paused_at(90'000.0, 44'100.0)};
        bench.send(bench.transport.press_cue());
        bench.send(bench.transport.release_cue());
        bench.frame();
        CHECK(bench.send(bench.transport.press_cue()) == Commands{set_playing(kDeck, true)});
        bench.frame();
        CHECK(bench.send(bench.transport.release_cue()) == back_to(90'000.0));
    }

    SECTION("PLAY while CUE is held plays on") {
        Bench bench{paused_at(44'100.0, 44'100.0)};
        const bool read_first = GENERATE(true, false);
        CAPTURE(read_first);
        bench.send(bench.transport.press_cue());
        if (read_first) {
            bench.settle();
            bench.play_to(50'000.0);
        }
        bench.send(bench.transport.press_play());
        CHECK(bench.transport.play_lit());
        CHECK(bench.send(bench.transport.release_cue()).empty());
        bench.settle();
        CHECK(bench.deck.playing);
        CHECK(bench.transport.play_lit());
        CHECK(!bench.transport.cue_lit());
    }

    SECTION("the track's end comes while CUE is held") {
        Bench bench{paused_at(440'000.0, 440'000.0)};
        bench.send(bench.transport.press_cue());
        bench.settle();
        bench.deck.playing = false;
        bench.deck.position = 441'000.0;
        bench.frame();
        CHECK(bench.send(bench.transport.release_cue()) == back_to(440'000.0));
    }

    SECTION("another track while CUE is held") {
        Bench bench{paused_at(44'100.0, 44'100.0)};
        bench.send(bench.transport.press_cue());
        bench.settle();
        const bool empty = GENERATE(true, false);
        CAPTURE(empty);
        bench.deck = empty ? DeckInfo{} : loaded_deck(8);
        bench.frame();
        CHECK(bench.send(bench.transport.release_cue()).empty());
        CHECK(bench.send(bench.transport.release_all()).empty());
    }

    SECTION("a lost ring while CUE is held") {
        Bench bench{paused_at(44'100.0, 44'100.0)};
        bench.send(bench.transport.press_cue());
        bench.transport.lose();
        CHECK(bench.transport.release_cue().empty());
        CHECK(bench.transport.release_all().empty());
        // What was sent isn't awaited either.
        bench.frame();
        CHECK(!bench.transport.play_lit());
    }

    SECTION("everything is let go") {
        Bench bench{paused_at(44'100.0, 44'100.0)};
        bench.send(bench.transport.press_cue());
        bench.send(bench.transport.press_nudge(Nudge::Faster, false));
        bench.settle();
        bench.play_to(50'000.0);
        bench.send(bench.transport.release_all());
        bench.settle();
        CHECK(!bench.deck.playing);
        CHECK(bench.deck.position == 44'100.0);
        CHECK(bench.deck.rate == 1.0);
        CHECK(bench.transport.release_cue().empty());
        CHECK(bench.transport.release_nudge(Nudge::Faster).empty());
    }

    SECTION("an empty deck does nothing") {
        Bench bench{DeckInfo{}};
        CHECK(bench.transport.press_play().empty());
        CHECK(bench.transport.press_cue().empty());
        CHECK(bench.transport.release_cue().empty());
        CHECK(bench.transport.press_nudge(Nudge::Faster, false).empty());
        CHECK(bench.transport.release_nudge(Nudge::Faster).empty());
        CHECK(bench.transport.set_tempo(1.05).empty());
        CHECK(!bench.transport.cue_lit());
        CHECK(!bench.transport.play_lit());
    }

    SECTION("before the engine has said anything") {
        Transport transport{kDeck};
        CHECK(transport.press_play().empty());
        CHECK(transport.press_cue().empty());
        CHECK(transport.release_cue().empty());
    }
}

TEST_CASE("Transport: tempo and nudge", "[deck-views]") {
    using Catch::Approx;
    const auto rate_of = [](const Commands& commands) {
        REQUIRE(commands.size() == 1);
        REQUIRE(commands.front().type == ks::ipc::CommandType::SetRate);
        return real(commands.front());
    };

    SECTION("the tempo, as it's asked for and as it is") {
        Bench bench;
        CHECK(bench.transport.tempo() == 1.0);
        CHECK(bench.send(bench.transport.set_tempo(1.05)) == Commands{set_rate(kDeck, 1.05)});
        CHECK(bench.transport.tempo() == 1.05);
        bench.settle();
        CHECK(bench.transport.tempo() == 1.05);
        // Another client's, beyond the slider.
        bench.deck.rate = 1.5;
        bench.frame();
        CHECK(bench.transport.tempo() == 1.5);
    }

    SECTION("a nudge is 2%, or 4%, of the tempo") {
        const double tempo = GENERATE(1.0, 0.93, 1.5, -1.0);
        const auto [nudge, fast, factor] =
            GENERATE(table<Nudge, bool, double>({{Nudge::Slower, false, 0.98},
                                                 {Nudge::Faster, false, 1.02},
                                                 {Nudge::Slower, true, 0.96},
                                                 {Nudge::Faster, true, 1.04}}));
        CAPTURE(tempo, fast, factor);
        Bench bench;
        bench.deck.rate = tempo;
        bench.deck.playing = true;
        bench.frame();
        CHECK(rate_of(bench.send(bench.transport.press_nudge(nudge, fast))) ==
              Approx(tempo * factor).epsilon(1e-12));
        CHECK(bench.transport.tempo() == tempo);
        bench.frame();
        CHECK(bench.transport.tempo() == tempo);
        bench.settle();
        CHECK(bench.transport.tempo() == tempo);
        // Exactly, not nearly.
        CHECK(rate_of(bench.send(bench.transport.release_nudge(nudge))) == tempo);
        CHECK(bench.transport.tempo() == tempo);
        bench.settle();
        CHECK(bench.deck.rate == tempo);
        CHECK(bench.transport.tempo() == tempo);
        CHECK(bench.transport.release_nudge(nudge).empty());
    }

    SECTION("the slider moves during a nudge") {
        Bench bench;
        bench.send(bench.transport.press_nudge(Nudge::Slower, true));
        bench.settle();
        CHECK(rate_of(bench.send(bench.transport.set_tempo(1.05))) ==
              Approx(1.05 * 0.96).epsilon(1e-12));
        CHECK(bench.transport.tempo() == 1.05);
        bench.settle();
        CHECK(bench.transport.tempo() == 1.05);
        CHECK(rate_of(bench.send(bench.transport.release_nudge(Nudge::Slower))) == 1.05);
    }

    SECTION("quick taps don't move the tempo") {
        Bench bench;
        bench.deck.rate = 1.03;
        bench.frame();
        const bool read = GENERATE(true, false);
        CAPTURE(read);
        for (int tap = 0; tap < 5; ++tap) {
            CAPTURE(tap);
            CHECK(rate_of(bench.send(bench.transport.press_nudge(Nudge::Faster, false))) ==
                  Approx(1.03 * 1.02).epsilon(1e-12));
            bench.frame();
            CHECK(rate_of(bench.send(bench.transport.release_nudge(Nudge::Faster))) == 1.03);
            if (read) {
                bench.settle();
            } else {
                bench.frame();
            }
        }
        bench.settle();
        CHECK(bench.deck.rate == 1.03);
    }

    SECTION("a press just after a release, with half of it read") {
        // The engine has read the nudge, but not its end.
        Bench bench;
        bench.send(bench.transport.press_nudge(Nudge::Faster, false));
        bench.settle();
        bench.send(bench.transport.release_nudge(Nudge::Faster));
        bench.frame();
        CHECK(bench.transport.tempo() == 1.0);
        CHECK(rate_of(bench.send(bench.transport.press_nudge(Nudge::Faster, false))) ==
              Approx(1.02).epsilon(1e-12));
        CHECK(rate_of(bench.send(bench.transport.release_nudge(Nudge::Faster))) == 1.0);
    }

    SECTION("both are held: the last one counts") {
        Bench bench;
        bench.send(bench.transport.press_nudge(Nudge::Faster, false));
        bench.settle();
        CHECK(rate_of(bench.send(bench.transport.press_nudge(Nudge::Slower, false))) ==
              Approx(0.98).epsilon(1e-12));
        bench.settle();
        SECTION("the first is let go first") {
            CHECK(bench.send(bench.transport.release_nudge(Nudge::Faster)).empty());
            CHECK(rate_of(bench.send(bench.transport.release_nudge(Nudge::Slower))) == 1.0);
        }
        SECTION("the last is let go first") {
            CHECK(rate_of(bench.send(bench.transport.release_nudge(Nudge::Slower))) == 1.0);
            CHECK(bench.send(bench.transport.release_nudge(Nudge::Faster)).empty());
        }
    }

    SECTION("another track during a nudge: letting go still restores the tempo") {
        Bench bench;
        bench.deck.rate = 1.03;
        bench.frame();
        bench.send(bench.transport.press_nudge(Nudge::Faster, false));
        bench.settle();
        const bool empty = GENERATE(true, false);
        CAPTURE(empty);
        const double kept = bench.deck.rate;
        bench.deck = empty ? DeckInfo{} : loaded_deck(8);
        bench.deck.rate = kept;
        bench.frame();
        CHECK(rate_of(bench.send(bench.transport.release_nudge(Nudge::Faster))) == 1.03);
    }

    SECTION("a lost ring during a nudge") {
        Bench bench;
        bench.send(bench.transport.press_nudge(Nudge::Faster, false));
        bench.transport.lose();
        CHECK(bench.transport.release_nudge(Nudge::Faster).empty());
        CHECK(bench.transport.release_all().empty());
    }
}

// ---- With the real engine ----------------------------------------------------------

namespace {

constexpr std::uint32_t kRate = 48'000;
constexpr std::size_t kSmallBlock = 16;
/// Longer than any fade: 20 ms.
constexpr std::size_t kSettled = 960 / kSmallBlock;

/// An engine with a track on deck kDeck, rendered in blocks of 16 frames, and the
/// deck's buttons.
class Offline {
public:
    explicit Offline(double cue) {
        REQUIRE(engine_->attach_at(kSlot, *ring_));
        track_.publish(kTrackFrames, true);
        REQUIRE(engine_->load(kDeck, track_));
        render(kSettled);
        push(set_cue_point(kDeck, cue));
        push(seek(kDeck, cue));
        render(kSettled);
        REQUIRE(deck().position == cue);
    }

    void render(std::size_t blocks) {
        for (std::size_t i = 0; i < blocks; ++i) {
            std::array<std::array<float, kSmallBlock>, 4> out{};
            const std::array<std::span<float>, 4> views{out[0], out[1], out[2], out[3]};
            const ks::engine::RenderResult result =
                core_.try_render(ks::engine::Block{.channels = views,
                                                   .frames = kSmallBlock,
                                                   .sample_rate = kRate,
                                                   .host_time = kStart,
                                                   .output_latency = {},
                                                   .resumed = false});
            REQUIRE(result == ks::engine::RenderResult::Rendered);
        }
        read();
    }

    void push(const Command& command) {
        REQUIRE(producer_.try_push(
            ks::ipc::CommandSlot{.sequence = ++sequence_,
                                 .type = static_cast<std::uint32_t>(command.type),
                                 .target = command.target,
                                 .payload = command.payload}));
    }

    /// Sends `commands`, all at once or with a block between them.
    void send(const Commands& commands, bool together) {
        for (const Command& command : commands) {
            push(command);
            if (!together) {
                render(1);
            }
        }
        if (!commands.empty()) {
            transport.sent(sequence_, now_);
        }
    }

    [[nodiscard]] const DeckInfo& deck() const { return std::span{snapshot_.decks}[kDeck]; }

    Transport transport{kDeck};

private:
    static constexpr std::size_t kSlot = 3;
    static constexpr std::uint64_t kTrackFrames = 200'000;

    void read() {
        REQUIRE(ks::client::read_state(*state_, snapshot_));
        now_ += milliseconds{1};
        transport.update(deck(), std::span{snapshot_.clients}[kSlot].last_sequence, now_);
    }

    std::vector<float> samples_ = std::vector<float>(2 * kTrackFrames, 0.25F);
    ks::engine::Track track_{samples_, 44'100, 7};
    std::unique_ptr<ks::ipc::CommandRing> ring_ = std::make_unique<ks::ipc::CommandRing>();
    ks::ipc::RingProducer<ks::ipc::CommandSlot, ks::ipc::kCommandRingCapacity> producer_{*ring_};
    std::unique_ptr<ks::ipc::EngineState> state_ = std::make_unique<ks::ipc::EngineState>();
    std::unique_ptr<ks::engine::Engine> engine_ = std::make_unique<ks::engine::Engine>(*state_);
    ks::engine::RenderCore core_{*engine_};
    ks::client::Snapshot snapshot_;
    std::uint64_t sequence_ = 0;
    Clock::time_point now_ = kStart;
};

} // namespace

TEST_CASE("Transport: back to the cue point", "[deck-views]") {
    const bool together = GENERATE(true, false);
    const double cue = GENERATE(0.0, 44'100.0, 50'000.25);
    // A fade is 240 frames, so 15 blocks: from before its start to after its end.
    const auto blocks = static_cast<std::size_t>(GENERATE(range(0, 20), values({200})));
    CAPTURE(together, cue, blocks);
    Offline engine{cue};

    SECTION("when CUE is let go") {
        engine.send(engine.transport.press_cue(), together);
        engine.render(blocks);
        engine.send(engine.transport.release_cue(), together);
        engine.render(kSettled);
        CHECK(!engine.deck().playing);
        CHECK(engine.deck().position == cue);
        CHECK(engine.transport.cue_lit());

        // And again, which finds it there.
        engine.send(engine.transport.press_cue(), together);
        engine.render(kSettled);
        CHECK(engine.deck().playing);
        CHECK(engine.deck().cue == cue);
        CHECK(engine.deck().position > cue);
    }

    SECTION("when CUE is pressed while it plays") {
        engine.send(engine.transport.press_play(), together);
        engine.render(blocks + 1);
        engine.send(engine.transport.press_cue(), together);
        engine.render(kSettled);
        engine.send(engine.transport.release_cue(), together);
        engine.render(kSettled);
        CHECK(!engine.deck().playing);
        CHECK(engine.deck().position == cue);
        CHECK(engine.deck().cue == cue);
    }
}
