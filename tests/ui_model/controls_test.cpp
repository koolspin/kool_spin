// SPDX-License-Identifier: GPL-3.0-or-later
// What the acceptance tests leave out of the sliders, the switches, the keys,
// and how many decks are shown (specs/deck-views/spec.md requirements 3, 22 to
// 24, 26, and 27).

#include <ks/ui_model/controls.h>

#include <ks/client/snapshot.h>
#include <ks/ipc/state.h>
#include <ks/ui_model/session_line.h>
#include <ks/ui_model/unread.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <chrono>
#include <limits>

namespace {

using namespace std::chrono_literals;
using Catch::Approx;
using ks::client::DeckInfo;
using ks::client::Side;
using ks::ui_model::Clock;
using ks::ui_model::DecksShown;
using ks::ui_model::KeyAction;
using ks::ui_model::KeyPress;
using ks::ui_model::Keys;
using ks::ui_model::kUnreadFor;
using ks::ui_model::Slider;
using ks::ui_model::SliderControl;
using ks::ui_model::Switch;
using ks::ui_model::Unread;

constexpr Clock::time_point kStart{1h};

} // namespace

TEST_CASE("Unread: until it's read or too old", "[ui-model]") {
    Unread<bool> unread;
    CHECK(!unread.value());

    unread.sent(false, 5, kStart);
    unread.update(4, kStart + kUnreadFor - 1ms);
    CHECK(unread.value() == false);

    SECTION("read") {
        unread.update(5, kStart + 1ms);
        CHECK(!unread.value());
    }
    SECTION("a later command read too") {
        unread.update(9, kStart + 1ms);
        CHECK(!unread.value());
    }
    SECTION("too old") {
        unread.update(4, kStart + kUnreadFor);
        CHECK(!unread.value());
    }
    SECTION("another one starts the wait again") {
        unread.sent(true, 6, kStart + 400ms);
        unread.update(5, kStart + 600ms);
        CHECK(unread.value() == true);
        unread.update(6, kStart + 601ms);
        CHECK(!unread.value());
    }
    SECTION("forgotten") {
        unread.forget();
        CHECK(!unread.value());
    }
}

TEST_CASE("Slider: movements that send nothing", "[ui-model]") {
    SliderControl tempo{Slider::Tempo};
    tempo.update(1.5, 0, kStart);

    // Against the end, a rate beyond it stays as another client set it.
    tempo.wheel(1.0, false);
    CHECK(!tempo.to_send());
    CHECK(tempo.value() == 1.5);

    tempo.drag(-0.5, false); // Not grabbed.
    tempo.wheel(0.0, false);
    tempo.move(std::numeric_limits<double>::quiet_NaN());
    CHECK(!tempo.to_send());
    CHECK(tempo.value() == 1.5);

    tempo.update(1.0, 0, kStart);
    tempo.reset(); // It's there already.
    CHECK(!tempo.to_send());
}

TEST_CASE("Slider: a grab continues from what it shows", "[ui-model]") {
    SliderControl fader{Slider::Fader};
    fader.update(1.0, 0, kStart);

    SECTION("a value that's unread") {
        fader.move(-0.4);
        fader.sent(1, kStart);
        fader.grab();
        fader.update(1.0, 0, kStart + 8ms);
        fader.drag(-0.1, false);
        CHECK(fader.value() == Approx(0.5));
    }
    SECTION("a value that's unsent") {
        fader.move(-0.4);
        fader.grab();
        fader.let_go();
        CHECK(fader.to_send().value_or(-1.0) == Approx(0.6));
    }
}

TEST_CASE("Slider: works again after a lost ring", "[ui-model]") {
    SliderControl fader{Slider::Fader};
    fader.update(1.0, 0, kStart);
    fader.move(-0.4);
    fader.sent(7, kStart);
    fader.lose();
    CHECK(fader.value() == 1.0);

    // The new ring's numbers start again.
    fader.update(0.8, 0, kStart + 1s);
    CHECK(fader.value() == 0.8);
    fader.grab();
    fader.drag(-0.3, false);
    CHECK(fader.to_send().value_or(-1.0) == Approx(0.5));
    fader.sent(1, kStart + 1s);
    fader.let_go();
    fader.update(0.8, 0, kStart + 1s + 8ms);
    CHECK(fader.value() == Approx(0.5));
}

TEST_CASE("Switch: what the next press starts from", "[ui-model]") {
    Switch<bool> phones;
    phones.update(false, 0, kStart);
    CHECK(!phones.value());

    SECTION("two quick presses are on and then off") {
        phones.sent(!phones.value(), 1, kStart);
        CHECK(phones.value());
        phones.update(false, 0, kStart + 8ms);
        CHECK(phones.value());
        phones.sent(!phones.value(), 2, kStart + 8ms);
        CHECK(!phones.value());
        // Only the first one has been read.
        phones.update(true, 1, kStart + 16ms);
        CHECK(!phones.value());
        phones.update(false, 2, kStart + 24ms);
        CHECK(!phones.value());
    }
    SECTION("never read") {
        phones.sent(true, 1, kStart);
        phones.update(false, 0, kStart + kUnreadFor);
        CHECK(!phones.value());
    }
    SECTION("a lost ring") {
        phones.sent(true, 1, kStart);
        phones.lose();
        CHECK(!phones.value());
    }
    SECTION("a side, and another client that moves it") {
        Switch<Side> side;
        side.update(Side::Thru, 0, kStart);
        side.sent(Side::B, 1, kStart);
        side.update(Side::Thru, 0, kStart + 8ms);
        CHECK(side.value() == Side::B);
        side.update(Side::A, 1, kStart + 16ms);
        CHECK(side.value() == Side::A);
    }
}

TEST_CASE("Keys: places and what they hold", "[ui-model]") {
    Keys keys;

    SECTION("place 0 is a key like any other") {
        // On macOS, it's A's.
        CHECK(keys.press(U'A', 0, false, false, 2));
        CHECK(!keys.release(1));
        CHECK(keys.release(0) == KeyPress{.action = KeyAction::Cue, .deck = 0});
        CHECK(!keys.release(0));
    }
    SECTION("a release says how the nudge was pressed") {
        const KeyPress fast{.action = KeyAction::Faster, .deck = 1, .fast = true};
        CHECK(keys.press(U'P', 33, true, false, 2) == fast);
        CHECK(!keys.press(U'P', 33, false, true, 2));
        CHECK(keys.release(33) == fast);
    }
    SECTION("a press whose release was missed holds once") {
        CHECK(keys.press(U'K', 45, false, false, 2));
        CHECK(keys.press(U'K', 45, false, false, 2));
        CHECK(keys.release_all().size() == 1);
    }
    SECTION("a repeat after everything was let go holds nothing") {
        CHECK(keys.press(U'K', 45, false, false, 2));
        CHECK(keys.release_all().size() == 1);
        CHECK(!keys.press(U'K', 45, false, true, 2));
        CHECK(!keys.release(45));
        // Pressed again, it does.
        CHECK(keys.press(U'K', 45, false, false, 2));
        CHECK(keys.release(45));
    }
    SECTION("Shift does nothing to the keys for no deck") {
        CHECK(keys.press(U'V', 55, true, false, 2) == KeyPress{.action = KeyAction::CrossfaderToA});
        CHECK(keys.press(U'+', 21, true, true, 2) == KeyPress{.action = KeyAction::ZoomIn});
    }
}

TEST_CASE("Decks shown: both of the other decks", "[ui-model]") {
    DecksShown shown;
    std::array<DeckInfo, ks::ipc::kStateDecks> decks{};
    decks[2].loaded = true;
    decks[2].track_id = 5;
    decks[3].loaded = true;
    decks[3].track_id = 6;
    decks[2].playing = true;
    decks[3].playing = true;
    shown.update(decks);
    CHECK(shown.count() == 4);

    // One of them still plays.
    decks[2].playing = false;
    shown.update(decks);
    CHECK(!shown.can_show_two());
    shown.show(2);
    CHECK(shown.count() == 4);

    decks[3].playing = false;
    shown.update(decks);
    shown.show(2);
    CHECK(shown.count() == 2);

    // A new track on one, while the other's stays.
    decks[3].track_id = 7;
    shown.update(decks);
    CHECK(shown.count() == 4);
    shown.show(2);

    // The same track, unloaded and loaded again.
    decks[2].loaded = false;
    shown.update(decks);
    CHECK(shown.count() == 2);
    decks[2].loaded = true;
    shown.update(decks);
    CHECK(shown.count() == 4);
}
