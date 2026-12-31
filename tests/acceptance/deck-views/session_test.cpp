// SPDX-License-Identifier: GPL-3.0-or-later
// Acceptance test for specs/deck-views/spec.md: the window in a real session. It
// runs kool_spin, so it can't run in a build loop's sandbox.

#include <ks/ipc/state.h>
#include <ks/ui_model/controls.h>

#include "restart_support.h"
#include "stage_support.h"
#include "ui_support.h"
#include "window_support.h"
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <QPointF>
#include <Qt>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string_view>

namespace {

using namespace ks::deck_views::test;
using Catch::Approx;
using ks::engine_restart::test::real_of;
using ks::engine_restart::test::start_playing;
using ks::engine_restart::test::write_sine;
using ks::ui_process::test::Files;

constexpr double kRate = ks::engine_restart::test::kRate;

CATCH_REGISTER_LISTENER(ApplicationListener)

} // namespace

TEST_CASE("Deck views: a real session", "[ui][deck-views]") {
    const SharedApplication application;
    const Files files;
    const auto first = write_sine(files.path(), "first.wav", 60);
    const auto second = write_sine(files.path(), "second.wav", 60);
    const auto session = start_playing(first);
    const auto& state = session->client.state;
    const auto deck = [&state](std::size_t index) {
        return state.deck(index).value_or(ks::ipc::DeckState{});
    };
    const auto mixer = [&state] { return state.mixer().value_or(ks::ipc::MixerState{}); };
    const auto playing = [&deck](std::size_t index) {
        return (deck(index).flags & ks::ipc::kDeckPlaying) != 0;
    };

    {
        Window window{session->session.dir()};
        Hands hands{window};
        REQUIRE(window.says("deck1Name", "first.wav"));

        // Loaded from the window, onto a deck that isn't shown yet.
        window.fill("deck3Path", second);
        window.click("deck3Load");
        REQUIRE(window.says("deck3Name", "second.wav"));
        REQUIRE(window.until([&] { return window.visible("deck3Panel"); }));
        REQUIRE(window.until([&] { return (deck(2).flags & ks::ipc::kDeckComplete) != 0; }));

        // Cued: a place in the overview, a cue point there, and a preview.
        window.click("deck3Overview");
        REQUIRE(window.until(
            [&] { return std::abs(real_of(deck(2).position) - (30.0 * kRate)) < kRate; }));
        const double place = real_of(deck(2).position);
        window.click("deck3Cue");
        REQUIRE(window.until([&] { return real_of(deck(2).cue) == place; }));
        REQUIRE(window.until([&] { return hands.lit("deck3Cue"); }));
        hands.mouse_down("deck3Cue");
        CHECK(window.until([&] { return real_of(deck(2).position) > place + (0.1 * kRate); }));
        CHECK(playing(2));
        hands.mouse_up("deck3Cue");
        CHECK(window.until([&] { return !playing(2) && real_of(deck(2).position) == place; }));

        // Played, by key, and nudged.
        hands.type({.key = Qt::Key_X, .scan_code = 53});
        CHECK(window.until([&] { return playing(2); }));
        CHECK(window.says("deck3State", "playing"));
        hands.mouse_down("deck3Faster");
        CHECK(window.until([&] { return std::abs(real_of(deck(2).rate) - 1.02) < 1e-9; }));
        hands.mouse_up("deck3Faster");
        CHECK(window.until([&] { return real_of(deck(2).rate) == 1.0; }));

        // Faded.
        for (const std::string_view slider : {"crossfader", "deck3Fader", "deck3TempoSlider"}) {
            const QPointF from = hands.place(slider).center();
            const QPointF to = from + hands.way(slider, -0.25);
            hands.mouse_down(from);
            hands.mouse_move(to);
            hands.mouse_up(to);
        }
        window.click("deck3Phones");
        window.click("deck3SideThru");
        CHECK(window.until([&] {
            const ks::ipc::ChannelState channel = mixer().channels.at(2);
            return std::abs(real_of(mixer().crossfader) - 0.25) < 0.02 &&
                   std::abs(real_of(channel.fader) - 0.75) < 0.02 && channel.cue == 1 &&
                   channel.side == 2 && std::abs(real_of(deck(2).rate) - 0.96) < 0.002;
        }));
    }

    // Another ks-ui, whose window has everything where the engine has it.
    Window window{session->session.dir()};
    const Hands hands{window};
    REQUIRE(window.says("deck3Name", "second.wav"));
    REQUIRE(window.until([&] { return window.visible("deck3Panel"); }));
    CHECK(window.until([&] {
        const ks::ipc::ChannelState channel = mixer().channels.at(2);
        return hands.position("crossfader") == Approx(real_of(mixer().crossfader)) &&
               hands.position("deck3Fader") == Approx(real_of(channel.fader)) &&
               hands.lit("deck3Phones") && hands.lit("deck3SideThru") && hands.lit("deck3Play");
    }));
    CHECK(
        hands.position("deck3TempoSlider") ==
        Approx(ks::ui_model::slider_position(ks::ui_model::Slider::Tempo, real_of(deck(2).rate))));
    CHECK(hands.position("deck1Fader") == 1.0);
    CHECK(hands.lit("deck1SideA"));
    CHECK(window.text("deck1State") == "paused");
}
