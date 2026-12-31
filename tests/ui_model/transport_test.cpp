// SPDX-License-Identifier: GPL-3.0-or-later
// What the acceptance tests leave out of CUE, PLAY, the tempo, and the nudges
// (specs/deck-views/spec.md requirements 12 to 18 and 22): commands that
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
using ks::client::seek;
using ks::client::set_cue_point;
using ks::client::set_playing;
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

TEST_CASE("Transport: CUE and PLAY that aren't sent or read", "[ui-model]") {
    DeckInfo deck = deck_at(1.0);
    deck.position = 500.0;
    deck.cue = 500.0;
    Transport transport{kDeck};
    transport.update(deck, 0, kStart);
    const Commands back{set_playing(kDeck, false), seek(kDeck, 500.0)};

    SECTION("a PLAY that isn't sent lights nothing") {
        CHECK(transport.press_play() == Commands{set_playing(kDeck, true)});
        CHECK(!transport.play_lit());
        CHECK(transport.press_play() == Commands{set_playing(kDeck, true)});
    }
    SECTION("a CUE that isn't sent holds nothing") {
        CHECK(transport.press_cue() == Commands{set_playing(kDeck, true)});
        CHECK(transport.release_cue().empty());
        CHECK(transport.release_all().empty());
    }
    SECTION("a cue point that isn't sent isn't set") {
        deck.position = 900.0;
        transport.update(deck, 0, kStart);
        CHECK(transport.press_cue() == Commands{set_cue_point(kDeck, 900.0)});
        CHECK(!transport.cue_lit());
    }
    SECTION("a held CUE lasts longer than its command counts") {
        CHECK(!transport.press_cue().empty());
        transport.sent(1, kStart);
        transport.update(deck, 0, kStart + 10s);
        CHECK(transport.cue_lit());
        CHECK(!transport.play_lit());
        CHECK(transport.release_cue() == back);
    }
    SECTION("a PLAY that isn't sent leaves CUE held") {
        CHECK(!transport.press_cue().empty());
        transport.sent(1, kStart);
        CHECK(transport.press_play() == Commands{set_playing(kDeck, true)});
        CHECK(transport.release_cue() == back);
    }
    SECTION("a release that isn't sent ends the hold, and the engine's state shows") {
        CHECK(!transport.press_cue().empty());
        transport.sent(1, kStart);
        deck.playing = true;
        transport.update(deck, 1, kStart + 8ms);
        CHECK(transport.release_cue() == back);
        CHECK(transport.play_lit());
        CHECK(!transport.cue_lit());
        CHECK(transport.release_cue().empty());
    }
    SECTION("only half of going back has been read") {
        CHECK(!transport.press_cue().empty());
        transport.sent(1, kStart);
        CHECK(transport.release_cue() == back);
        transport.sent(3, kStart);
        deck.position = 700.0;
        transport.update(deck, 2, kStart + 8ms);
        CHECK(transport.cue_lit());
        CHECK(transport.press_cue() == Commands{set_playing(kDeck, true)});
    }
}

TEST_CASE("Transport: PLAY while CUE is held after going back", "[ui-model]") {
    DeckInfo deck = deck_at(1.0);
    deck.playing = true;
    deck.position = 9'000.0;
    deck.cue = 500.0;
    Transport transport{kDeck};
    transport.update(deck, 0, kStart);
    CHECK(transport.press_cue() == Commands{set_playing(kDeck, false), seek(kDeck, 500.0)});
    transport.sent(2, kStart);
    CHECK(transport.press_play() == Commands{set_playing(kDeck, true)});
    transport.sent(3, kStart);
    CHECK(transport.play_lit());
    CHECK(!transport.cue_lit());
    CHECK(transport.release_cue().empty());
}

TEST_CASE("Transport: the deck in its row", "[ui-model]") {
    DeckInfo deck = deck_at(1.0);
    deck.position = 500.0;
    deck.cue = 100.0;
    Transport transport{kDeck};
    transport.update(deck, 0, kStart);
    CHECK(transport.in_row(deck) == deck);

    SECTION("a paused one is where it was sent") {
        CHECK(!transport.seek_to(900.0).empty());
        CHECK(transport.in_row(deck).position == 500.0);
        transport.sent(1, kStart);
        CHECK(transport.in_row(deck).position == 900.0);
        CHECK(transport.in_row(deck).cue == 100.0);
        // Another client has moved it on since.
        deck.position = 950.0;
        transport.update(deck, 1, kStart + 8ms);
        CHECK(transport.in_row(deck) == deck);
    }
    SECTION("PLAY that isn't read doesn't move it") {
        CHECK(!transport.press_play().empty());
        transport.sent(1, kStart);
        CHECK(transport.in_row(deck) == deck);
    }
    SECTION("one that plays is where it's heard") {
        deck.playing = true;
        transport.update(deck, 0, kStart);
        CHECK(!transport.press_cue().empty());
        transport.sent(2, kStart);
        CHECK(transport.in_row(deck) == deck);
    }
    SECTION("the cue point is where it was sent") {
        CHECK(!transport.press_cue().empty());
        transport.sent(1, kStart);
        CHECK(transport.in_row(deck).cue == 500.0);
        CHECK(transport.in_row(deck).position == 500.0);
    }
    SECTION("not with another track") {
        CHECK(!transport.seek_to(900.0).empty());
        transport.sent(1, kStart);
        deck.track_id = 8;
        CHECK(transport.in_row(deck) == deck);
        CHECK(transport.in_row(DeckInfo{}) == DeckInfo{});
    }
}

TEST_CASE("Transport: everything let go is one batch", "[ui-model]") {
    DeckInfo deck = deck_at(1.05);
    Transport transport{kDeck};
    transport.update(deck, 0, kStart);
    CHECK(!transport.press_cue().empty());
    transport.sent(1, kStart);
    CHECK(!transport.press_nudge(Nudge::Slower, false).empty());
    transport.sent(2, kStart);
    // The nudge's press leaves CUE held.
    CHECK(transport.cue_lit());
    CHECK(transport.release_all() ==
          Commands{set_playing(kDeck, false), seek(kDeck, 0.0), set_rate(kDeck, 1.05)});
    transport.sent(5, kStart);
    // All of it counts until the last has been read.
    deck.playing = true;
    deck.position = 700.0;
    deck.rate = 1.05 * (1.0 - kNudge);
    transport.update(deck, 2, kStart + 8ms);
    CHECK(!transport.play_lit());
    CHECK(transport.cue_lit());
    CHECK(transport.tempo() == 1.05);
}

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
