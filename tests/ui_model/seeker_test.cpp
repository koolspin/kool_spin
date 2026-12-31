// SPDX-License-Identifier: GPL-3.0-or-later
// Seeking by hand, in the overview and in a deck's row
// (specs/deck-views/spec.md requirements 9, 10, 14, and 22).

#include <ks/ui_model/seeker.h>

#include <ks/client/command.h>
#include <ks/client/snapshot.h>
#include <ks/ui_model/session_line.h>
#include <ks/ui_model/transport.h>
#include <ks/ui_model/unread.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <chrono>
#include <cstdint>
#include <optional>

namespace {

using namespace std::chrono_literals;
using Catch::Approx;
using ks::client::DeckInfo;
using ks::client::seek;
using ks::client::set_cue_point;
using ks::client::set_playing;
using ks::ui_model::Clock;
using ks::ui_model::Commands;
using ks::ui_model::kUnreadFor;
using ks::ui_model::Seeker;
using ks::ui_model::Transport;

constexpr Clock::time_point kStart{1h};
constexpr std::uint32_t kDeck = 1;

// The row: 10 s across 1,000 pixels, so a pixel is 441 frames.
constexpr int kSpan = 10;
constexpr double kWidth = 1'000.0;
constexpr double kPixel = 441.0;

/// 10 s, paused at 200,000, all of it decoded.
DeckInfo paused_deck() {
    DeckInfo deck;
    deck.loaded = true;
    deck.complete = true;
    deck.track_id = 7;
    deck.track_sample_rate = 44'100;
    deck.track_frames = 441'000;
    deck.frames_ready = 441'000;
    deck.position = 200'000.0;
    deck.rate = 1.0;
    return deck;
}

DeckInfo another_track() {
    DeckInfo deck = paused_deck();
    deck.track_id = 8;
    return deck;
}

/// The target in `sought`, or one that no test expects.
double frame_of(const std::optional<double>& sought) {
    return sought.value_or(-1.0);
}

} // namespace

TEST_CASE("Seeker: the overview", "[ui-model]") {
    DeckInfo deck = paused_deck();
    deck.playing = GENERATE(false, true);
    CAPTURE(deck.playing);
    Seeker seeker;
    CHECK(!seeker.overview_target(deck));
    CHECK(!seeker.let_go_overview(deck));
    seeker.grab_overview(deck, 100.0, 1'000.0);

    SECTION("the line follows the hand, which seeks once, when it lets go") {
        CHECK(frame_of(seeker.overview_target(deck)) == Approx(44'100.0));
        seeker.move_overview(600.0, 1'000.0);
        seeker.update(deck);
        CHECK(frame_of(seeker.overview_target(deck)) == Approx(264'600.0));
        CHECK(!seeker.to_send());
        CHECK(frame_of(seeker.let_go_overview(deck)) == Approx(264'600.0));
        CHECK(!seeker.overview_target(deck));
        CHECK(!seeker.let_go_overview(deck));
    }
    SECTION("no further than what has been decoded when it lets go") {
        deck.complete = false;
        deck.frames_ready = 100'000;
        seeker.move_overview(5'000.0, 1'000.0);
        CHECK(frame_of(seeker.overview_target(deck)) == 100'000.0);
        deck.frames_ready = 150'000;
        CHECK(frame_of(seeker.let_go_overview(deck)) == 150'000.0);
    }
    SECTION("cancelled, or without a ring, it seeks nowhere") {
        if (GENERATE(false, true)) {
            seeker.cancel();
        } else {
            seeker.lose();
        }
        seeker.move_overview(600.0, 1'000.0);
        CHECK(!seeker.overview_target(deck));
        CHECK(!seeker.let_go_overview(deck));
    }
    SECTION("another track, or none, ends it for good") {
        const DeckInfo other = GENERATE(another_track(), DeckInfo{});
        CHECK(!seeker.overview_target(other));
        seeker.update(other);
        seeker.update(deck);
        seeker.move_overview(600.0, 1'000.0);
        CHECK(!seeker.let_go_overview(deck));
    }
    SECTION("another track that no frame has shown yet") {
        CHECK(!seeker.let_go_overview(another_track()));
    }
    SECTION("it doesn't start on an empty deck, or without a length") {
        DeckInfo unknown = deck;
        unknown.complete = false;
        unknown.track_frames = 0;
        seeker.cancel();
        seeker.grab_overview(DeckInfo{}, 100.0, 1'000.0);
        CHECK(!seeker.let_go_overview(DeckInfo{}));
        seeker.grab_overview(unknown, 100.0, 1'000.0);
        CHECK(!seeker.let_go_overview(deck));
    }
}

TEST_CASE("Seeker: the row", "[ui-model]") {
    DeckInfo deck = paused_deck();
    Seeker seeker;
    seeker.grab_row(deck);

    SECTION("taking it, or not moving, seeks nowhere") {
        CHECK(!seeker.to_send());
        seeker.drag_row(deck, 0.0, kSpan, kWidth);
        CHECK(!seeker.to_send());
        seeker.let_go_row();
        CHECK(!seeker.to_send());
    }
    SECTION("the distance is from where it began, wherever the deck is meanwhile") {
        seeker.drag_row(deck, 30.0, kSpan, kWidth);
        CHECK(frame_of(seeker.to_send()) == Approx(200'000.0 - (30.0 * kPixel)));
        seeker.sent();
        CHECK(!seeker.to_send());
        deck.position = 200'000.0 - (30.0 * kPixel);
        seeker.update(deck);
        for (int move = 1; move <= 50; ++move) {
            seeker.drag_row(deck, 30.0 - (2.0 * move), kSpan, kWidth);
        }
        CHECK(frame_of(seeker.to_send()) == Approx(200'000.0 + (70.0 * kPixel)));
        seeker.sent();
        // Let go where it is.
        seeker.drag_row(deck, -70.0, kSpan, kWidth);
        CHECK(!seeker.to_send());
    }
    SECTION("a full ring: the latest is kept, after it has been let go too") {
        seeker.drag_row(deck, 10.0, kSpan, kWidth);
        CHECK(seeker.to_send());
        seeker.update(deck);
        seeker.drag_row(deck, 20.0, kSpan, kWidth);
        if (GENERATE(false, true)) {
            seeker.let_go_row();
        } else {
            seeker.cancel();
        }
        seeker.update(deck);
        seeker.drag_row(deck, 90.0, kSpan, kWidth);
        CHECK(frame_of(seeker.to_send()) == Approx(200'000.0 - (20.0 * kPixel)));
        // The next hold goes on from there.
        seeker.grab_row(deck);
        seeker.drag_row(deck, 5.0, kSpan, kWidth);
        CHECK(frame_of(seeker.to_send()) == Approx(200'000.0 - (25.0 * kPixel)));
    }
    SECTION("within the track") {
        seeker.drag_row(deck, 1e6, kSpan, kWidth);
        CHECK(frame_of(seeker.to_send()) == 0.0);
        seeker.drag_row(deck, -1e6, kSpan, kWidth);
        CHECK(frame_of(seeker.to_send()) == 441'000.0);
        // It's still under the hand.
        seeker.drag_row(deck, 1.0, kSpan, kWidth);
        CHECK(frame_of(seeker.to_send()) == Approx(200'000.0 - kPixel));
    }
    SECTION("zoomed, or with another tempo, on the way") {
        seeker.drag_row(deck, 30.0, kSpan, kWidth);
        double pixel = kPixel;
        int span = kSpan;
        if (GENERATE(false, true)) {
            span *= 2;
            pixel *= 2.0;
        } else {
            deck.rate = 1.05;
            pixel *= 1.05;
        }
        seeker.drag_row(deck, 30.0, span, kWidth);
        CHECK(frame_of(seeker.to_send()) == Approx(200'000.0 - (30.0 * kPixel)));
        seeker.drag_row(deck, 40.0, span, kWidth);
        CHECK(frame_of(seeker.to_send()) == Approx(200'000.0 - (30.0 * kPixel) - (10.0 * pixel)));
    }
    SECTION("playing, another track, or none ends it for good, unsent movements too") {
        DeckInfo playing = deck;
        playing.playing = true;
        const DeckInfo other = GENERATE_COPY(playing, another_track(), DeckInfo{});
        seeker.drag_row(deck, 10.0, kSpan, kWidth);
        if (GENERATE(false, true)) {
            seeker.update(other);
        } else {
            seeker.drag_row(other, 20.0, kSpan, kWidth);
        }
        CHECK(!seeker.to_send());
        seeker.drag_row(deck, 30.0, kSpan, kWidth);
        CHECK(!seeker.to_send());
    }
    SECTION("without a ring") {
        seeker.drag_row(deck, 10.0, kSpan, kWidth);
        seeker.lose();
        CHECK(!seeker.to_send());
        seeker.drag_row(deck, 30.0, kSpan, kWidth);
        CHECK(!seeker.to_send());
    }
    SECTION("it doesn't start on a deck that plays, or an empty one") {
        seeker.let_go_row();
        DeckInfo playing = deck;
        playing.playing = true;
        seeker.grab_row(GENERATE_COPY(playing, DeckInfo{}));
        seeker.drag_row(deck, 30.0, kSpan, kWidth);
        CHECK(!seeker.to_send());
    }
}

TEST_CASE("Seeker: with the deck's buttons", "[ui-model]") {
    const DeckInfo deck = paused_deck();
    Transport transport{kDeck};
    Seeker seeker;
    transport.update(deck, 0, kStart);
    seeker.grab_row(transport.state());

    SECTION("CUE straight after a drag sets the cue point where the hand has put it") {
        seeker.drag_row(transport.state(), 100.0, kSpan, kWidth);
        const double target = frame_of(seeker.to_send());
        CHECK(target == Approx(200'000.0 - (100.0 * kPixel)));
        CHECK(transport.seek_to(target) == Commands{seek(kDeck, target)});
        transport.sent(1, kStart);
        seeker.sent();
        seeker.let_go_row();
        CHECK(transport.state().position == target);
        CHECK(transport.press_cue() == Commands{set_cue_point(kDeck, target)});
        transport.sent(2, kStart);
        CHECK(transport.state().cue == target);
        CHECK(transport.cue_lit());
    }
    SECTION("a PLAY that hasn't been read ends the drag") {
        CHECK(transport.press_play() == Commands{set_playing(kDeck, true)});
        transport.sent(1, kStart);
        CHECK(transport.state().playing);
        seeker.drag_row(transport.state(), 100.0, kSpan, kWidth);
        CHECK(!seeker.to_send());
    }
}

TEST_CASE("Transport: seeking", "[ui-model]") {
    const DeckInfo deck = paused_deck();
    Transport transport{kDeck};
    CHECK(transport.seek_to(5.0).empty());
    transport.update(deck, 0, kStart);
    CHECK(transport.state() == deck);

    SECTION("not sent") {
        CHECK(transport.seek_to(5.0) == Commands{seek(kDeck, 5.0)});
        CHECK(transport.state() == deck);
    }
    SECTION("sent, until it's read or too old, or the ring is lost") {
        CHECK(!transport.seek_to(5.0).empty());
        transport.sent(3, kStart);
        transport.update(deck, 2, kStart + kUnreadFor - 1ms);
        CHECK(transport.state().position == 5.0);
        switch (GENERATE(0, 1, 2)) {
        case 0:
            transport.update(deck, 3, kStart + 8ms);
            break;
        case 1:
            transport.update(deck, 2, kStart + kUnreadFor);
            break;
        default:
            transport.lose();
        }
        CHECK(transport.state() == deck);
    }
    SECTION("while CUE is held, letting go still goes back") {
        DeckInfo at_cue = deck;
        at_cue.cue = at_cue.position;
        transport.update(at_cue, 0, kStart);
        CHECK(!transport.press_cue().empty());
        transport.sent(1, kStart);
        CHECK(transport.seek_to(5.0) == Commands{seek(kDeck, 5.0)});
        transport.sent(2, kStart);
        CHECK(transport.release_cue() ==
              Commands{set_playing(kDeck, false), seek(kDeck, 200'000.0)});
    }
    SECTION("an empty deck") {
        transport.update(DeckInfo{}, 0, kStart);
        CHECK(transport.seek_to(5.0).empty());
        CHECK(transport.state() == DeckInfo{});
    }
}
