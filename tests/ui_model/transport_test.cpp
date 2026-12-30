// SPDX-License-Identifier: GPL-3.0-or-later
// What the acceptance tests leave out of the tempo and the nudges
// (specs/deck-views/spec.md requirements 16 to 18 and 22): commands that
// couldn't be sent, or that the engine doesn't read.

#include <ks/ui_model/transport.h>

#include <ks/client/command.h>
#include <ks/client/snapshot.h>
#include <ks/ui_model/session_line.h>
#include <ks/ui_model/unread.h>

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <cstdint>

namespace {

using namespace std::chrono_literals;
using ks::client::DeckInfo;
using ks::client::set_rate;
using ks::ui_model::Clock;
using ks::ui_model::Commands;
using ks::ui_model::kFastNudge;
using ks::ui_model::kNudge;
using ks::ui_model::kUnreadFor;
using ks::ui_model::Nudge;
using ks::ui_model::Transport;

constexpr Clock::time_point kStart{1h};
/// Not deck 1, so that a target that's always 0 shows.
constexpr std::uint32_t kDeck = 3;

DeckInfo deck_at(double rate) {
    DeckInfo deck;
    deck.loaded = true;
    deck.track_id = 7;
    deck.rate = rate;
    return deck;
}

} // namespace

TEST_CASE("Transport: a tempo that isn't sent or read", "[ui-model]") {
    Transport transport{kDeck};
    transport.update(deck_at(1.02), 0, kStart);

    SECTION("not sent") {
        CHECK(transport.set_tempo(1.05) == Commands{set_rate(kDeck, 1.05)});
        CHECK(transport.tempo() == 1.02);
    }
    SECTION("sent, but never read") {
        CHECK(!transport.set_tempo(1.05).empty());
        transport.sent(1, kStart);
        transport.update(deck_at(1.02), 0, kStart + kUnreadFor - 1ms);
        CHECK(transport.tempo() == 1.05);
        transport.update(deck_at(1.02), 0, kStart + kUnreadFor);
        CHECK(transport.tempo() == 1.02);
    }
    SECTION("sent, and then the ring is lost") {
        CHECK(!transport.set_tempo(1.05).empty());
        transport.sent(1, kStart);
        transport.lose();
        CHECK(transport.tempo() == 1.02);
    }
    SECTION("what an earlier press asked for doesn't count with a later one") {
        CHECK(!transport.press_nudge(Nudge::Faster, false).empty());
        CHECK(!transport.set_tempo(1.05).empty());
        transport.sent(1, kStart);
        CHECK(transport.tempo() == 1.05);
        CHECK(transport.release_nudge(Nudge::Faster).empty());
    }
}

TEST_CASE("Transport: a nudge that isn't sent or read", "[ui-model]") {
    Transport transport{kDeck};
    transport.update(deck_at(1.05), 0, kStart);

    SECTION("a press that isn't sent holds nothing") {
        CHECK(!transport.press_nudge(Nudge::Faster, false).empty());
        CHECK(transport.release_nudge(Nudge::Faster).empty());
        CHECK(transport.release_all().empty());
    }

    CHECK(!transport.press_nudge(Nudge::Faster, false).empty());
    transport.sent(1, kStart);

    SECTION("a held one lasts longer than its command counts") {
        transport.update(deck_at(1.05 * (1.0 + kNudge)), 1, kStart + 10s);
        CHECK(transport.tempo() == 1.05);
        CHECK(transport.release_all() == Commands{set_rate(kDeck, 1.05)});
        transport.sent(2, kStart + 10s);
        CHECK(transport.tempo() == 1.05);
        CHECK(transport.release_nudge(Nudge::Faster).empty());
    }
    SECTION("if another one isn't sent, the first still counts") {
        CHECK(transport.press_nudge(Nudge::Slower, true) ==
              Commands{set_rate(kDeck, 1.05 * (1.0 - kFastNudge))});
        CHECK(transport.release_nudge(Nudge::Slower).empty());
        CHECK(transport.release_nudge(Nudge::Faster) == Commands{set_rate(kDeck, 1.05)});
    }
    SECTION("if its release isn't sent, the engine's rate shows") {
        const double bent = 1.05 * (1.0 + kNudge);
        transport.update(deck_at(bent), 1, kStart + 8ms);
        CHECK(!transport.release_nudge(Nudge::Faster).empty());
        CHECK(transport.tempo() == bent);
        CHECK(transport.release_nudge(Nudge::Faster).empty());
    }
    SECTION("if the slider's tempo isn't sent, the one before is restored") {
        CHECK(!transport.set_tempo(0.95).empty());
        CHECK(transport.tempo() == 1.05);
        CHECK(transport.release_nudge(Nudge::Faster) == Commands{set_rate(kDeck, 1.05)});
    }
    SECTION("the deck is emptied: the slider sends nothing, but the release does") {
        DeckInfo empty;
        empty.rate = 1.05 * (1.0 + kNudge);
        transport.update(empty, 1, kStart + 8ms);
        CHECK(transport.set_tempo(0.95).empty());
        CHECK(transport.press_nudge(Nudge::Slower, false).empty());
        CHECK(transport.release_nudge(Nudge::Faster) == Commands{set_rate(kDeck, 1.05)});
    }
}
