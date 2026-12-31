// SPDX-License-Identifier: GPL-3.0-or-later
// Seeking with the mouse, and the cue point in a deck's row
// (specs/deck-views/spec.md requirements 9 to 11, 22, 24, and 27), with a
// session that the test makes up.

#include <ks/client/command.h>
#include <ks/client/snapshot.h>
#include <ks/ipc/command.h>
#include <ks/ipc/spsc_ring.h>

#include "model_support.h"
#include "stage_support.h"
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <QPointF>
#include <QRectF>
#include <Qt>
#include <cstddef>
#include <vector>

namespace {

using Catch::Approx;
using ks::client::seek;
using ks::client::set_playing;
using ks::deck_views::test::Command;
using ks::deck_views::test::Key;
using ks::deck_views::test::loaded_deck;
using ks::deck_views::test::real;
using ks::deck_views::test::Stage;
using ks::ipc::CommandType;
using Commands = std::vector<Command>;

constexpr Key kCueKey{.key = Qt::Key_A, .scan_code = 38};
constexpr Key kPlayKey{.key = Qt::Key_S, .scan_code = 39};

/// Deck 1, paused in the middle of its 10 s, at its cue point.
void put_at_cue(Stage& stage) {
    stage.engine.decks[0].position = 220'500.0;
    stage.engine.decks[0].cue = 220'500.0;
    stage.frames();
}

/// In deck 1's row, `pixels` to the right of the playhead.
QPointF in_row(const Stage& stage, double pixels) {
    const QRectF rows = stage.place("waveforms");
    return {rows.center().x() + pixels, rows.top() + (rows.height() / 8.0)};
}

/// In deck 1's overview, `part` of the way along.
QPointF in_overview(const Stage& stage, double part) {
    const QRectF overview = stage.place("deck1Overview");
    return {overview.left() + (part * overview.width()), overview.center().y()};
}

/// Where the overview has its line for the position.
double overview_line(const Stage& stage) {
    const QRectF overview = stage.place("deck1Overview");
    return (stage.place("deck1OverviewPosition").center().x() - overview.left()) / overview.width();
}

/// How far the cue point's mark in the row is from the playhead.
double cue_mark(const Stage& stage) {
    REQUIRE(stage.window.visible("deck1RowCue"));
    return stage.place("deck1RowCue").center().x() - stage.place("waveforms").center().x();
}

double frames_per_pixel(const Stage& stage) {
    return stage.property("waveforms", "span").toInt() * 44'100.0 /
           stage.place("waveforms").width();
}

/// Leaves no room in the ring.
void fill_ring(Stage& stage) {
    for (std::size_t i = 0; i < ks::ipc::kCommandRingCapacity; ++i) {
        stage.click("deck2Play");
    }
}

} // namespace

TEST_CASE("Seeking: the row goes with the hand", "[ui]") {
    Stage stage;
    put_at_cue(stage);
    CHECK(cue_mark(stage) == Approx(0.0).margin(0.01));
    stage.mouse_down(in_row(stage, 100.0));

    SECTION("before the engine has read it") {
        stage.mouse_move(in_row(stage, 140.0));
        stage.frames();
        CHECK(cue_mark(stage) == Approx(40.0).margin(0.01));
        stage.mouse_move(in_row(stage, 70.0));
        stage.frames();
        CHECK(cue_mark(stage) == Approx(-30.0).margin(0.01));
    }
    SECTION("to a cue point that's set in the same frame as the last movement") {
        stage.mouse_move(in_row(stage, 60.0));
        stage.key_down(kCueKey);
        const Commands commands = stage.commands();
        REQUIRE(commands.size() == 2);
        CHECK(commands[0].type == CommandType::Seek);
        CHECK(commands[1].type == CommandType::SetCuePoint);
        CHECK(real(commands[0]) == Approx(220'500.0 + (40.0 * frames_per_pixel(stage))));
        CHECK(real(commands[1]) == real(commands[0]));
        CHECK(cue_mark(stage) == Approx(0.0).margin(0.01));
        stage.key_up(kCueKey);
        CHECK(stage.commands().empty());
    }
    SECTION("until the deck plays") {
        stage.mouse_move(in_row(stage, 60.0));
        stage.type(kPlayKey);
        stage.mouse_move(in_row(stage, 0.0));
        const Commands commands = stage.commands();
        REQUIRE(commands.size() == 2);
        CHECK(commands[0].type == CommandType::Seek);
        CHECK(commands[1] == set_playing(0, true));
        // Paused again, the hand would have to take it again.
        stage.type(kPlayKey);
        CHECK(stage.commands() == Commands{set_playing(0, false)});
        stage.mouse_move(in_row(stage, 200.0));
        stage.mouse_up(in_row(stage, 200.0));
        CHECK(stage.commands().empty());
    }
    SECTION("when the ring has room again") {
        // With the mouse, so it takes the row again afterwards.
        stage.mouse_up(in_row(stage, 100.0));
        fill_ring(stage);
        stage.mouse_down(in_row(stage, 100.0));
        stage.mouse_move(in_row(stage, 90.0));
        stage.frames();
        stage.mouse_move(in_row(stage, 80.0));
        stage.mouse_up(in_row(stage, 80.0));
        stage.frames();
        CHECK(stage.window.text("sessionLine").empty());
        CHECK(stage.engine.read().size() == ks::ipc::kCommandRingCapacity);
        const Commands commands = stage.commands();
        REQUIRE(commands.size() == 1);
        CHECK(commands[0].type == CommandType::Seek);
        CHECK(real(commands[0]) == Approx(220'500.0 + (20.0 * frames_per_pixel(stage))));
    }
}

TEST_CASE("Seeking: the window takes the hand away", "[ui]") {
    Stage stage;
    stage.activate(true);
    put_at_cue(stage);

    SECTION("from the overview, which doesn't seek") {
        stage.mouse_down(in_overview(stage, 0.8));
        stage.frames();
        CHECK(overview_line(stage) == Approx(0.8).margin(0.01));
        stage.activate(false);
        stage.frames();
        CHECK(overview_line(stage) == Approx(0.5).margin(0.01));
        stage.mouse_up(in_overview(stage, 0.8));
    }
    SECTION("from the row, which stays where it is") {
        stage.mouse_down(in_row(stage, 0.0));
        stage.activate(false);
        stage.mouse_move(in_row(stage, 50.0));
        stage.mouse_up(in_row(stage, 50.0));
    }
    SECTION("when another track is loaded") {
        stage.mouse_down(in_overview(stage, 0.8));
        stage.frames();
        stage.engine.decks[0] = loaded_deck(9);
        stage.frames();
        CHECK(overview_line(stage) == Approx(0.0).margin(0.01));
        stage.mouse_up(in_overview(stage, 0.8));
    }
    CHECK(stage.commands().empty());
}

TEST_CASE("Seeking: in the overview", "[ui]") {
    Stage stage;
    put_at_cue(stage);

    SECTION("it stands at the target before the engine has read it") {
        stage.click("deck1Overview");
        stage.mouse_down(in_overview(stage, 0.25));
        stage.mouse_up(in_overview(stage, 0.25));
        stage.frames();
        CHECK(overview_line(stage) == Approx(0.25).margin(0.01));
        CHECK(stage.commands().size() == 2);
    }
    SECTION("a quick second press seeks too") {
        stage.double_click("deck1Overview");
        CHECK(stage.commands() == Commands{seek(0, 220'500.0), seek(0, 220'500.0)});
    }
    SECTION("a full ring says so") {
        fill_ring(stage);
        CHECK(stage.window.text("sessionLine").empty());
        stage.mouse_down(in_overview(stage, 0.8));
        stage.mouse_up(in_overview(stage, 0.8));
        CHECK(stage.window.text("sessionLine") == "Can't seek deck 1: the ring is full");
        stage.frames();
        CHECK(overview_line(stage) == Approx(0.5).margin(0.01));
        CHECK(stage.engine.read().size() == ks::ipc::kCommandRingCapacity);
        // Like a button's, it isn't tried again.
        CHECK(stage.commands().empty());
    }
}

TEST_CASE("Seeking: the cue point goes with the row", "[ui]") {
    Stage stage;
    put_at_cue(stage);
    stage.engine.decks[0].position += 20.0 * frames_per_pixel(stage);
    stage.frames();
    CHECK(cue_mark(stage) == Approx(-20.0).margin(0.01));

    SECTION("which is zoomed") {
        stage.wheel("waveforms", 1);
        stage.frames();
        CHECK(cue_mark(stage) == Approx(-40.0).margin(0.01));
    }
    SECTION("where CUE has set it before the engine has read that") {
        stage.type(kCueKey);
        stage.frames();
        CHECK(cue_mark(stage) == Approx(0.0).margin(0.01));
    }
    SECTION("and there's none on an empty deck") {
        stage.engine.decks[0] = ks::client::DeckInfo{};
        stage.frames();
        CHECK(!stage.window.visible("deck1RowCue"));
    }
}
