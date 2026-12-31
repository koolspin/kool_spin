// SPDX-License-Identifier: GPL-3.0-or-later
// Acceptance tests for specs/deck-views/spec.md requirements 3, 16, 20, 22 to
// 24, 26, and 27: the sliders, the keys, and how many decks are shown.

#include <ks/ui_model/controls.h>

#include <ks/client/snapshot.h>
#include <ks/ipc/state.h>

#include "model_support.h"
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace ks::deck_views::test;
using Catch::Approx;
using ks::client::DeckInfo;
using ks::ui_model::DecksShown;
using ks::ui_model::KeyAction;
using ks::ui_model::KeyPress;
using ks::ui_model::Keys;
using ks::ui_model::level_text;
using ks::ui_model::Slider;
using ks::ui_model::slider_position;
using ks::ui_model::slider_value;
using ks::ui_model::SliderControl;

constexpr double kInf = std::numeric_limits<double>::infinity();
constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();
constexpr std::array kSliders{Slider::Tempo,     Slider::Trim,           Slider::Fader,
                              Slider::MainLevel, Slider::HeadphoneLevel, Slider::CueMix,
                              Slider::Crossfader};

Approx near(double value) {
    return Approx(value).margin(1e-9);
}

/// A slider, and an engine that reads what it sends once settle() is called.
class Hand {
public:
    explicit Hand(Slider slider, double engine) : control{slider}, value{engine} { frame(); }

    /// A frame: sends what there is to send, if the ring has room. What was sent.
    std::optional<double> frame(bool room = true, milliseconds later = kFrame) {
        now_ += later;
        control.update(value, read_, now_);
        const std::optional<double> wanted = control.to_send();
        if (wanted && room) {
            control.sent(++sent_, now_);
            last_ = wanted;
        }
        return wanted;
    }

    /// The engine reads everything that was sent, and a frame shows it.
    void settle() {
        value = last_.value_or(value);
        read_ = sent_;
        CHECK(!frame());
    }

    SliderControl control;
    /// The engine's.
    double value;

private:
    std::optional<double> last_;
    std::uint64_t sent_ = 0;
    std::uint64_t read_ = 0;
    Clock::time_point now_ = kStart;
};

} // namespace

TEST_CASE("Controls: sliders", "[deck-views]") {
    SECTION("positions and values") {
        const auto check = [](Slider slider, double position, double value) {
            CAPTURE(static_cast<int>(slider), position, value);
            CHECK(slider_position(slider, value) == near(position));
            CHECK(slider_value(slider, position) == near(value));
        };
        check(Slider::Tempo, 0.0, 0.92);
        check(Slider::Tempo, 0.5, 1.0);
        check(Slider::Tempo, 1.0, 1.08);
        check(Slider::Trim, 0.0, -12.0);
        check(Slider::Trim, 0.5, 0.0);
        check(Slider::Trim, 0.75, 6.0);
        check(Slider::Trim, 1.0, 12.0);
        for (const Slider level : {Slider::MainLevel, Slider::HeadphoneLevel}) {
            check(level, 1.0, 0.0);
            // A gain of a quarter.
            check(level, 0.5, -12.041'199'826'559'248);
            check(level, 0.1, -40.0);
            CHECK(slider_value(level, 0.0) == -kInf);
            CHECK(slider_position(level, -kInf) == 0.0);
            CHECK(slider_position(level, 3.0) == 1.0);
        }
        for (const Slider plain : {Slider::Fader, Slider::CueMix, Slider::Crossfader}) {
            check(plain, 0.0, 0.0);
            check(plain, 0.3, 0.3);
            check(plain, 1.0, 1.0);
        }
        // The centres are exact: a deck at its own speed is at 1, not nearly.
        CHECK(slider_value(Slider::Tempo, 0.5) == 1.0);
        CHECK(slider_value(Slider::Trim, 0.5) == 0.0);
        CHECK(slider_value(Slider::MainLevel, 1.0) == 0.0);
    }

    SECTION("beyond the ends, and what isn't a number") {
        CHECK(slider_position(Slider::Tempo, 1.5) == 1.0);
        CHECK(slider_position(Slider::Tempo, -1.0) == 0.0);
        CHECK(slider_position(Slider::Trim, -kInf) == 0.0);
        for (const Slider slider : kSliders) {
            CAPTURE(static_cast<int>(slider));
            CHECK(slider_position(slider, kNaN) == 0.0);
            CHECK(slider_position(slider, kInf) == 1.0);
            CHECK(slider_value(slider, -0.5) == slider_value(slider, 0.0));
            CHECK(slider_value(slider, 1.5) == slider_value(slider, 1.0));
        }
    }

    SECTION("dB as text") {
        CHECK(level_text(3.0) == "+3.0 dB");
        CHECK(level_text(-8.94) == "-8.9 dB");
        CHECK(level_text(12.0) == "+12.0 dB");
        CHECK(level_text(0.0) == "0.0 dB");
        CHECK(level_text(-0.0) == "0.0 dB");
        CHECK(level_text(0.04) == "0.0 dB");
        CHECK(level_text(-0.04) == "0.0 dB");
        CHECK(level_text(-kInf) == "-\u221E dB");
        CHECK(level_text(kInf) == "? dB");
        CHECK(level_text(kNaN) == "? dB");
    }

    SECTION("pressing changes nothing, and dragging is relative") {
        Hand hand{Slider::Fader, 0.6};
        hand.control.grab();
        CHECK(hand.control.held());
        CHECK(!hand.frame());
        CHECK(hand.control.value() == 0.6);
        hand.control.drag(-0.25, false);
        CHECK(hand.control.position() == near(0.35));
        CHECK(hand.frame().value_or(-1.0) == near(0.35));
        hand.control.drag(0.05, false);
        CHECK(hand.control.position() == near(0.4));
        hand.control.let_go();
        CHECK(!hand.control.held());
        CHECK(hand.frame().value_or(-1.0) == near(0.4));
    }

    SECTION("pressing and letting go sends nothing") {
        Hand hand{Slider::Tempo, 1.5};
        hand.control.grab();
        hand.control.let_go();
        CHECK(!hand.frame());
        CHECK(hand.control.value() == 1.5);
        CHECK(hand.control.position() == 1.0);
    }

    SECTION("a tenth with Shift, which can change on the way") {
        Hand hand{Slider::Crossfader, 0.5};
        hand.control.grab();
        hand.control.drag(0.2, true);
        CHECK(hand.control.position() == near(0.52));
        hand.control.drag(0.2, false);
        CHECK(hand.control.position() == near(0.72));
        hand.control.drag(-0.1, true);
        CHECK(hand.control.position() == near(0.71));
    }

    SECTION("it stops at its ends, and turns back at once") {
        Hand hand{Slider::Trim, 6.0};
        hand.control.grab();
        hand.control.drag(4.0, false);
        CHECK(hand.control.value() == 12.0);
        hand.control.drag(-0.25, false);
        CHECK(hand.control.value() == near(6.0));
        hand.control.drag(-9.0, false);
        CHECK(hand.control.value() == -12.0);
        hand.control.drag(0.5, false);
        CHECK(hand.control.value() == near(0.0));
    }

    SECTION("dragging from beyond its end starts at the end") {
        Hand hand{Slider::Tempo, 1.5};
        hand.control.grab();
        hand.control.drag(-0.5, false);
        CHECK(hand.control.value() == near(1.0));
    }

    SECTION("dragging a level from nothing") {
        Hand hand{Slider::MainLevel, -kInf};
        hand.control.grab();
        hand.control.drag(0.5, false);
        CHECK(hand.control.position() == near(0.5));
        hand.control.drag(-1.0, false);
        CHECK(hand.control.value() == -kInf);
    }

    SECTION("the wheel's steps") {
        const auto turned = [](Slider slider, double from, double clicks, bool fine) {
            Hand hand{slider, from};
            hand.control.wheel(clicks, fine);
            CHECK(hand.frame().value_or(-99.0) == hand.control.value());
            return hand.control.value();
        };
        CHECK(turned(Slider::Tempo, 1.0, 1.0, false) == near(1.001));
        CHECK(turned(Slider::Tempo, 1.0, -3.0, true) == near(0.9997));
        CHECK(turned(Slider::Trim, 0.0, 2.0, false) == near(1.0));
        CHECK(turned(Slider::Trim, 0.0, -1.0, true) == near(-0.05));
        CHECK(turned(Slider::Fader, 0.5, 1.0, false) == near(0.52));
        CHECK(turned(Slider::CueMix, 0.5, -1.0, true) == near(0.498));
        CHECK(turned(Slider::Crossfader, 0.99, 1.0, false) == 1.0);
        CHECK(slider_position(Slider::MainLevel, turned(Slider::MainLevel, 0.0, -1.0, false)) ==
              near(0.98));
        CHECK(slider_position(Slider::HeadphoneLevel,
                              turned(Slider::HeadphoneLevel, 0.0, -0.5, false)) == near(0.99));
    }

    SECTION("the wheel adds up before the engine reads") {
        Hand hand{Slider::Tempo, 1.0};
        for (int click = 0; click < 5; ++click) {
            hand.control.wheel(1.0, false);
            hand.frame();
        }
        CHECK(hand.control.value() == near(1.005));
    }

    SECTION("a key moves the crossfader") {
        Hand hand{Slider::Crossfader, 0.5};
        hand.control.move(-ks::ui_model::kKeyStep);
        CHECK(hand.frame().value_or(-1.0) == near(0.45));
        hand.control.move(9.0);
        CHECK(hand.frame().value_or(-1.0) == 1.0);
    }

    SECTION("to the centre, for those that have one") {
        const auto put_back = [](Slider slider, double from) {
            Hand hand{slider, from};
            hand.control.reset();
            return hand.frame();
        };
        CHECK(put_back(Slider::Tempo, 1.03) == 1.0);
        CHECK(put_back(Slider::Tempo, 1.5) == 1.0);
        CHECK(put_back(Slider::Trim, -7.0) == 0.0);
        CHECK(put_back(Slider::Crossfader, 0.1) == 0.5);
        for (const Slider slider :
             {Slider::Fader, Slider::MainLevel, Slider::HeadphoneLevel, Slider::CueMix}) {
            CAPTURE(static_cast<int>(slider));
            CHECK(!put_back(slider, slider_value(slider, 0.3)).has_value());
        }
    }
}

TEST_CASE("Controls: the hand and the engine", "[deck-views]") {
    Hand hand{Slider::Fader, 1.0};

    SECTION("it shows the engine's value, whoever set it") {
        hand.value = 0.25;
        CHECK(!hand.frame());
        CHECK(hand.control.value() == 0.25);
        CHECK(hand.control.position() == 0.25);
    }

    SECTION("in the hand, the engine doesn't count, however long it takes") {
        hand.control.grab();
        hand.control.drag(-0.5, false);
        hand.frame();
        hand.settle();
        hand.value = 0.9;
        for (int i = 0; i < 100; ++i) {
            CHECK(!hand.frame());
            CHECK(hand.control.value() == near(0.5));
        }
        hand.control.let_go();
        hand.frame();
        CHECK(hand.control.value() == 0.9);
    }

    SECTION("let go, it stays until the engine has read the last command") {
        hand.control.grab();
        hand.control.drag(-0.5, false);
        hand.frame();
        hand.control.drag(-0.1, false);
        hand.control.let_go();
        // Not sent yet.
        CHECK(hand.control.value() == near(0.4));
        CHECK(hand.frame().value_or(-1.0) == near(0.4));
        for (int i = 0; i < 10; ++i) {
            CHECK(!hand.frame());
            CHECK(hand.control.value() == near(0.4));
        }
        hand.settle();
        CHECK(hand.control.value() == near(0.4));
        hand.value = 0.7;
        hand.frame();
        CHECK(hand.control.value() == 0.7);
    }

    SECTION("the engine's word is the last, once it has read the command") {
        hand.control.wheel(-5.0, false);
        hand.frame();
        hand.settle();
        // It refused it, say.
        hand.value = 1.0;
        hand.frame();
        CHECK(hand.control.value() == 1.0);
    }

    SECTION("a command that's never read is forgotten after 500 ms") {
        hand.control.wheel(-5.0, false);
        hand.frame();
        CHECK(!hand.frame(true, milliseconds{400}));
        CHECK(hand.control.value() == near(0.9));
        CHECK(!hand.frame(true, milliseconds{200}));
        CHECK(hand.control.value() == 1.0);
    }

    SECTION("1,000 moves in a frame are one command") {
        hand.control.grab();
        for (int i = 0; i < 1'000; ++i) {
            hand.control.drag(-0.000'5, false);
        }
        CHECK(hand.frame().value_or(-1.0) == near(0.5));
        CHECK(!hand.frame());
    }

    SECTION("a full ring: the latest value goes when there's room") {
        hand.control.grab();
        hand.control.drag(-0.1, false);
        CHECK(hand.frame(false).value_or(-1.0) == near(0.9));
        hand.control.drag(-0.1, false);
        CHECK(hand.frame(false).value_or(-1.0) == near(0.8));
        hand.control.let_go();
        // Even after longer than a command is waited for.
        CHECK(hand.frame(false, milliseconds{600}).value_or(-1.0) == near(0.8));
        CHECK(hand.control.value() == near(0.8));
        CHECK(hand.frame(true).value_or(-1.0) == near(0.8));
        CHECK(!hand.frame());
        hand.settle();
        CHECK(hand.control.value() == near(0.8));
    }

    SECTION("a lost ring") {
        hand.control.grab();
        hand.control.drag(-0.5, false);
        hand.control.lose();
        CHECK(!hand.control.held());
        CHECK(!hand.control.to_send());
        CHECK(hand.control.value() == 1.0);
        // The mouse button may still be down.
        hand.control.drag(-0.1, false);
        CHECK(!hand.control.to_send());
        CHECK(hand.control.value() == 1.0);
    }
}

TEST_CASE("Controls: keys", "[deck-views]") {
    using enum KeyAction;
    struct Entry {
        char32_t key;
        KeyAction action;
        std::uint32_t deck;
    };
    const auto entry = [](char32_t key, KeyAction action, std::uint32_t deck) {
        return Entry{.key = key, .action = action, .deck = deck};
    };
    // The table of requirement 26.
    const std::array deck_keys{
        entry(U'A', Cue, 0),    entry(U'S', Play, 0),   entry(U'D', Phones, 0),
        entry(U'Q', Slower, 0), entry(U'W', Faster, 0), entry(U'K', Cue, 1),
        entry(U'L', Play, 1),   entry(U'J', Phones, 1), entry(U'O', Slower, 1),
        entry(U'P', Faster, 1), entry(U'Z', Cue, 2),    entry(U'X', Play, 2),
        entry(U'C', Phones, 2), entry(U'E', Slower, 2), entry(U'R', Faster, 2),
        entry(U',', Cue, 3),    entry(U'.', Play, 3),   entry(U'M', Phones, 3),
        entry(U'U', Slower, 3), entry(U'I', Faster, 3)};
    const std::array other_keys{entry(U'V', CrossfaderToA, 0), entry(U'N', CrossfaderToB, 0),
                                entry(U'B', CrossfaderCentre, 0), entry(U'+', ZoomIn, 0),
                                entry(U'-', ZoomOut, 0)};
    const auto is_held = [](KeyAction action) {
        return action == Cue || action == Slower || action == Faster;
    };
    Keys keys;

    SECTION("every deck's keys, shown or not") {
        for (const int shown : {2, 4}) {
            std::uint32_t place = 10;
            for (const Entry& each : deck_keys) {
                CAPTURE(shown, static_cast<char>(each.key), each.deck);
                const bool is_shown = std::cmp_less(each.deck, shown);
                const std::optional<KeyPress> pressed =
                    keys.press(each.key, ++place, false, false, shown);
                const KeyPress expected{.action = each.action, .deck = each.deck};
                CHECK(pressed == (is_shown ? std::optional{expected} : std::nullopt));
                // Its own repeats don't count.
                CHECK(!keys.press(each.key, place, false, true, shown));
                CHECK(keys.release(place) ==
                      (is_shown && is_held(each.action) ? std::optional{expected} : std::nullopt));
                CHECK(!keys.release(place));
            }
        }
    }

    SECTION("the keys for no deck, which repeat") {
        for (const Entry& each : other_keys) {
            CAPTURE(static_cast<char>(each.key));
            const std::optional expected{KeyPress{.action = each.action}};
            CHECK(keys.press(each.key, 5, false, false, 2) == expected);
            CHECK(keys.press(each.key, 5, false, true, 2) == expected);
            CHECK(!keys.release(5));
        }
    }

    SECTION("the keys that aren't ours") {
        for (const char32_t key : {U'F', U'G', U'H', U'T', U'Y', U'1', U' ', U';', U'/', U'<', U'>',
                                   U'\0', U'\u00C4', U'\U0001F3A7'}) {
            CAPTURE(static_cast<std::uint32_t>(key));
            CHECK(!keys.press(key, 5, false, false, 4));
            CHECK(!keys.release(5));
        }
    }

    SECTION("Shift, with every letter") {
        std::uint32_t place = 10;
        for (const Entry& each : deck_keys) {
            if (each.key < U'A') {
                continue;
            }
            CAPTURE(static_cast<char>(each.key));
            const bool nudge = each.action == Slower || each.action == Faster;
            CHECK(keys.press(each.key, ++place, true, false, 4) ==
                  KeyPress{.action = each.action, .deck = each.deck, .fast = nudge});
        }
    }

    SECTION("Shift pressed or let go before the key is") {
        // Its place is what counts: `,` with Shift is `<`.
        REQUIRE(keys.press(U',', 59, false, false, 4));
        CHECK(!keys.press(U'<', 59, true, true, 4));
        const std::optional<KeyPress> cue = keys.release(59);
        REQUIRE(cue);
        CHECK(cue.value_or(KeyPress{}).action == Cue);
        CHECK(cue.value_or(KeyPress{}).deck == 3);

        REQUIRE(keys.press(U'Q', 24, true, false, 2));
        const std::optional<KeyPress> nudge = keys.release(24);
        REQUIRE(nudge);
        CHECK(nudge.value_or(KeyPress{}).action == Slower);
        CHECK(nudge.value_or(KeyPress{}).deck == 0);
    }

    SECTION("a deck that's hidden while its key is down") {
        REQUIRE(keys.press(U'Z', 52, false, false, 4));
        CHECK(!keys.press(U'E', 26, false, false, 2));
        CHECK(keys.release(52) == KeyPress{.action = Cue, .deck = 2});
    }

    SECTION("everything is let go") {
        CHECK(keys.release_all().empty());
        REQUIRE(keys.press(U'A', 1, false, false, 2));
        REQUIRE(keys.press(U'P', 2, false, false, 2));
        REQUIRE(keys.press(U'S', 3, false, false, 2));
        const std::vector<KeyPress> all = keys.release_all();
        CHECK(all.size() == 2);
        CHECK(std::ranges::count(all, KeyPress{.action = Cue, .deck = 0}) == 1);
        CHECK(std::ranges::count(all, KeyPress{.action = Faster, .deck = 1}) == 1);
        CHECK(!keys.release(1));
        CHECK(!keys.release(2));
        CHECK(keys.release_all().empty());
        // It's still down, and repeats.
        CHECK(!keys.press(U'A', 1, false, true, 2));
    }
}

TEST_CASE("Controls: decks shown", "[deck-views]") {
    DecksShown shown;
    std::array<DeckInfo, ks::ipc::kStateDecks> decks{};
    CHECK(shown.count() == 2);

    const std::size_t extra = GENERATE(2U, 3U);
    CAPTURE(extra);
    DeckInfo& deck = std::span{decks}[extra];

    SECTION("decks 1 and 2 don't matter") {
        decks[0] = loaded_deck(1);
        decks[1] = loaded_deck(2);
        decks[1].playing = true;
        shown.update(decks);
        CHECK(shown.count() == 2);
        CHECK(shown.can_show_two());
    }

    SECTION("the user's choice") {
        shown.update(decks);
        shown.show(4);
        CHECK(shown.count() == 4);
        shown.update(decks);
        CHECK(shown.count() == 4);
        shown.show(2);
        CHECK(shown.count() == 2);
        for (const int wrong : {-1, 0, 1, 3, 5}) {
            shown.show(wrong);
            CHECK(shown.count() == 2);
        }
    }

    SECTION("a track shows them, once") {
        deck = loaded_deck(5);
        shown.update(decks);
        CHECK(shown.count() == 4);
        CHECK(shown.can_show_two());
        shown.show(2);
        shown.update(decks);
        CHECK(shown.count() == 2);
        // Another one does it again.
        deck = loaded_deck(6);
        shown.update(decks);
        CHECK(shown.count() == 4);
        // Unloading does nothing.
        shown.show(2);
        deck = DeckInfo{};
        shown.update(decks);
        CHECK(shown.count() == 2);
        // Nor does the other of the two while this one's track stays.
        deck = loaded_deck(6);
        shown.update(decks);
        CHECK(shown.count() == 4);
    }

    SECTION("playing shows them, and keeps them") {
        deck = loaded_deck(5);
        shown.update(decks);
        shown.show(2);
        deck.playing = true;
        shown.update(decks);
        CHECK(shown.count() == 4);
        CHECK(!shown.can_show_two());
        shown.show(2);
        CHECK(shown.count() == 4);
        deck.playing = false;
        shown.update(decks);
        CHECK(shown.count() == 4);
        CHECK(shown.can_show_two());
        shown.show(2);
        CHECK(shown.count() == 2);
    }

    SECTION("at start, with a track that plays") {
        deck = loaded_deck(5);
        deck.playing = true;
        shown.update(decks);
        CHECK(shown.count() == 4);
        CHECK(!shown.can_show_two());
    }
}
