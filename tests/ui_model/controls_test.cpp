// SPDX-License-Identifier: GPL-3.0-or-later
// What the acceptance tests leave out of a slider's behaviour
// (specs/deck-views/spec.md requirements 22 to 24).

#include <ks/ui_model/controls.h>

#include <ks/ui_model/session_line.h>
#include <ks/ui_model/unread.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <limits>

namespace {

using namespace std::chrono_literals;
using Catch::Approx;
using ks::ui_model::Clock;
using ks::ui_model::kUnreadFor;
using ks::ui_model::Slider;
using ks::ui_model::SliderControl;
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
