// SPDX-License-Identifier: GPL-3.0-or-later
// The window's frame, its controls, and the engine's answers
// (specs/deck-views/spec.md requirements 1 to 6, 12 to 17, and 22 to 25), with a
// session that the test makes up.

#include <ks/client/controls.h>

#include <ks/client/command.h>
#include <ks/ipc/command.h>

#include "model_support.h"
#include "stage_support.h"
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <QCoreApplication>
#include <QPoint>
#include <QPointF>
#include <QQuickItem>
#include <QQuickWindow>
#include <QRectF>
#include <QVariant>
#include <QWheelEvent>
#include <Qt>
#include <cmath>
#include <cstddef>
#include <memory>
#include <vector>

namespace {

using Catch::Approx;
using ks::client::seek;
using ks::client::set_playing;
using ks::client::set_rate;
using ks::deck_views::test::ApplicationListener;
using ks::deck_views::test::Command;
using ks::deck_views::test::Key;
using ks::deck_views::test::Stage;
using Commands = std::vector<Command>;

/// The rate that the one command in `commands` sets.
double rate_in(const Commands& commands) {
    CAPTURE(commands);
    REQUIRE(commands.size() == 1);
    REQUIRE(commands.front().type == ks::ipc::CommandType::SetRate);
    return ks::deck_views::test::real(commands.front());
}

CATCH_REGISTER_LISTENER(ApplicationListener)

} // namespace

TEST_CASE("Controls: PLAY counts as done until the engine has read it", "[ui]") {
    Stage stage;
    REQUIRE(stage.window.text("deck2Play") == "Play");
    stage.click("deck2Play");
    // At once, though the engine hasn't read it.
    CHECK(stage.window.text("deck2Play") == "Pause");
    CHECK(stage.window.text("deck1Play") == "Play");

    SECTION("so a second press pauses") {
        stage.click("deck2Play");
        CHECK(stage.window.text("deck2Play") == "Play");
        CHECK(stage.commands() == Commands{set_playing(1, true), set_playing(1, false)});
        CHECK(stage.window.text("deck2Play") == "Play");
    }
    SECTION("and then the engine's state counts") {
        CHECK(stage.commands() == Commands{set_playing(1, true)});
        CHECK(stage.window.text("deck2Play") == "Pause");
        // Another client pauses it.
        stage.engine.decks[1].playing = false;
        stage.frames();
        CHECK(stage.window.text("deck2Play") == "Play");
    }
    SECTION("but not for ever") {
        CHECK(stage.until([&stage] { return stage.window.text("deck2Play") == "Play"; }));
        CHECK(stage.engine.read() == Commands{set_playing(1, true)});
    }
    SECTION("nor in another session") {
        stage.window.made_up().connect(stage.engine.controls());
        CHECK(stage.window.text("deck2Play") == "Play");
    }
    SECTION("nor once the engine has gone") {
        // Its heartbeat stands still.
        CHECK(stage.window.until([&stage] { return !stage.window.enabled("deck2Play"); }));
        CHECK(stage.window.text("deck2Play") == "Play");
    }
}

TEST_CASE("Frame: how many decks are shown", "[ui]") {
    Stage stage{2};
    const auto shown = [&stage] { return stage.property("waveforms", "decks").toInt(); };
    REQUIRE(shown() == 2);
    CHECK(stage.lit("showTwo"));
    CHECK(!stage.lit("showFour"));
    CHECK(!stage.window.visible("deck3Panel"));
    CHECK(!stage.window.visible("deck3Tempo"));

    SECTION("by hand") {
        stage.click("showFour");
        stage.frames();
        CHECK(shown() == 4);
        CHECK(stage.lit("showFour"));
        CHECK(stage.window.visible("deck4Panel"));
        CHECK(stage.window.visible("deck4Tempo"));
        stage.click("showTwo");
        CHECK(shown() == 2);
    }
    SECTION("4 for a track on deck 3 and again for one of another session") {
        stage.load(2);
        stage.frames();
        CHECK(shown() == 4);
        stage.click("showTwo");
        stage.frames();
        CHECK(shown() == 2);
        // What's on a hidden deck stays up to date.
        CHECK(stage.window.text("deck3Name") == "a track.wav");
        // The same ID, from a kool_spin that has counted afresh.
        stage.window.made_up().connect(stage.engine.controls());
        stage.frames();
        CHECK(shown() == 4);
    }
    SECTION("4 for as long as deck 4 plays") {
        stage.load(3);
        stage.engine.decks[3].playing = true;
        stage.frames();
        CHECK(shown() == 4);
        CHECK(!stage.window.enabled("showTwo"));
        stage.click("showTwo");
        stage.frames();
        CHECK(shown() == 4);
    }
}

TEST_CASE("Frame: a message moves nothing", "[ui]") {
    Stage stage;
    REQUIRE(stage.window.text("sessionLine").empty());
    const QRectF rows = stage.place("waveforms");
    const QRectF panel = stage.place("deck4Panel");
    const QRectF library = stage.place("library");
    stage.window.made_up().lose();
    stage.frames();
    REQUIRE(!stage.window.text("sessionLine").empty());
    CHECK(stage.place("waveforms") == rows);
    CHECK(stage.place("deck4Panel") == panel);
    CHECK(stage.place("library") == library);
    // All of the longest one can be read, even in the smallest window.
    stage.window.window().resize(1'152, 720);
    stage.frames();
    CHECK(!stage.property("sessionLine", "truncated").toBool());
}

TEST_CASE("Frame: a row for each deck shown", "[ui]") {
    Stage stage;
    const QRectF four = stage.place("waveforms");
    // Its label is in the middle of its row.
    CHECK(std::abs(stage.place("deck4Waveform").center().y() -
                   (four.top() + (four.height() * 7.0 / 8.0))) <= 1.0);
    stage.click("showTwo");
    stage.frames();
    const QRectF two = stage.place("waveforms");
    CHECK(std::abs(stage.place("deck2Waveform").center().y() -
                   (two.top() + (two.height() * 3.0 / 4.0))) <= 1.0);
}

TEST_CASE("Frame: the time left", "[ui]") {
    Stage stage{1};
    stage.engine.decks[0].position = 44'100.0 * 2.5;
    stage.frames();
    CHECK(stage.window.text("deck1Position") == "0:02.5");
    CHECK(stage.window.text("deck1Left") == "-0:07.5");
    CHECK(stage.window.text("deck1Length") == "0:10.0");
    CHECK(stage.window.text("deck2Left").empty());
}

TEST_CASE("Controls: PLAY after a supervisor crash", "[ui]") {
    Stage stage;
    stage.click("deck1Play");
    stage.window.made_up().lose();
    // The ring still works, so what was sent still counts.
    CHECK(stage.window.text("deck1Play") == "Pause");
    stage.click("deck1Play");
    CHECK(stage.commands() == Commands{set_playing(0, true), set_playing(0, false)});
}

TEST_CASE("Controls: a button acts when it goes down", "[ui]") {
    Stage stage;

    SECTION("whatever it does") {
        stage.mouse_down("showTwo");
        CHECK(stage.lit("showTwo"));
        stage.mouse_up("showTwo");
        CHECK(stage.lit("showTwo"));
    }
    SECTION("and is held until the mouse button is let go, wherever that is") {
        stage.mouse_down("deck1Cue");
        CHECK(stage.commands() == Commands{set_playing(0, true)});
        CHECK(stage.property("deck1Cue", "held").toBool());
        const QPointF elsewhere = stage.place("deck2Name").center();
        stage.mouse_move(elsewhere);
        CHECK(stage.commands().empty());
        stage.mouse_up(elsewhere);
        CHECK(stage.commands() == Commands{set_playing(0, false), seek(0, 0.0)});
        CHECK(!stage.property("deck1Cue", "held").toBool());
    }
    SECTION("but not while it's disabled") {
        stage.engine.decks[0] = {};
        stage.frames();
        for (const char* const name : {"deck1Cue", "deck1Play", "deck1Slower", "deck1Faster"}) {
            CAPTURE(name);
            CHECK(!stage.window.enabled(name));
            stage.double_click(name);
        }
        CHECK(stage.commands().empty());
    }
}

TEST_CASE("Controls: a button that's disabled in the hand is let go", "[ui]") {
    Stage stage;
    stage.mouse_down("deck1Faster");
    CHECK(stage.commands() == Commands{set_rate(0, 1.02)});
    // The deck empties, but keeps its rate.
    stage.engine.decks[0] = {};
    stage.engine.decks[0].rate = 1.02;
    CHECK(stage.commands() == Commands{set_rate(0, 1.0)});
    CHECK(!stage.property("deck1Faster", "held").toBool());
    stage.mouse_up("deck1Faster");
    CHECK(stage.commands().empty());
}

TEST_CASE("Controls: Space works the button that has the keys", "[ui]") {
    Stage stage;
    stage.activate(true);
    const Key space{.key = Qt::Key_Space, .scan_code = 65};
    const auto focus = [&stage](const char* name) {
        stage.item(name).forceActiveFocus(Qt::TabFocusReason);
        REQUIRE(stage.item(name).hasActiveFocus());
    };
    focus("deck1Cue");

    SECTION("held, whatever its repeats") {
        stage.key_down(space);
        CHECK(stage.commands() == Commands{set_playing(0, true)});
        stage.key_up(space, Qt::NoModifier, true);
        stage.key_down(space, Qt::NoModifier, true);
        CHECK(stage.commands().empty());
        stage.key_up(space);
        CHECK(stage.commands() == Commands{set_playing(0, false), seek(0, 0.0)});
    }
    SECTION("with Shift") {
        focus("deck1Slower");
        stage.key_down(space, Qt::ShiftModifier);
        CHECK(stage.commands() == Commands{set_rate(0, 0.96)});
        stage.key_up(space);
        CHECK(stage.commands() == Commands{set_rate(0, 1.0)});
    }
    SECTION("not with Ctrl") {
        stage.key_down(space, Qt::ControlModifier);
        stage.key_up(space, Qt::ControlModifier);
        CHECK(stage.commands().empty());
    }
    SECTION("until another control has them") {
        stage.key_down(space);
        CHECK(stage.commands() == Commands{set_playing(0, true)});
        focus("deck1Play");
        CHECK(stage.commands() == Commands{set_playing(0, false), seek(0, 0.0)});
        stage.key_up(space);
        CHECK(stage.commands().empty());
    }
    SECTION("alone, while the mouse is on it too") {
        stage.key_down(space);
        stage.click("deck1Cue");
        CHECK(stage.commands() == Commands{set_playing(0, true)});
        stage.key_up(space);
        CHECK(stage.commands() == Commands{set_playing(0, false), seek(0, 0.0)});
    }
}

TEST_CASE("Controls: PLAY that doesn't fit into the ring", "[ui]") {
    Stage stage;
    // A ring's sender counts its own commands, so the window's must be the one
    // that fills it.
    for (std::size_t i = 0; i < ks::ipc::kCommandRingCapacity; ++i) {
        stage.click("deck1Play");
    }
    CHECK(stage.window.text("sessionLine").empty());
    stage.click("deck2Play");
    CHECK(stage.window.text("sessionLine") == "Can't play or pause deck 2: the ring is full");
    CHECK(stage.window.text("deck2Play") == "Play");
    CHECK(stage.engine.read().size() == ks::ipc::kCommandRingCapacity);

    // There's room again.
    stage.click("deck2Play");
    CHECK(stage.window.text("sessionLine").empty());
    CHECK(stage.commands() == Commands{set_playing(1, true)});
}

TEST_CASE("Tempo: the slider in the hand", "[ui]") {
    Stage stage;
    constexpr const char* kSlider = "deck1TempoSlider";
    const QPointF from = stage.place(kSlider).center();
    const auto to = [&stage, from](double part) { return from + stage.way(kSlider, part); };
    CHECK(stage.position(kSlider) == 0.5);
    CHECK(stage.property(kSlider, "travel").toDouble() >= 80.0);

    SECTION("follows it at once") {
        stage.mouse_down(from);
        stage.mouse_move(to(0.25));
        CHECK(stage.position(kSlider) == Approx(0.75));
        CHECK(rate_in(stage.commands()) == Approx(1.04));
        CHECK(stage.window.text("deck1Rate") == "+4.0 %");
        // Its neighbour doesn't.
        CHECK(stage.position("deck2TempoSlider") == 0.5);
    }
    SECTION("stops at its end and turns back at once") {
        stage.mouse_down(from);
        stage.mouse_move(to(3.0));
        CHECK(stage.position(kSlider) == 1.0);
        stage.mouse_move(to(2.75));
        CHECK(stage.position(kSlider) == Approx(0.75));
        // Many moves in a frame are one command.
        CHECK(rate_in(stage.commands()) == Approx(1.04));
    }
    SECTION("moves by a tenth with Shift, from where it is") {
        stage.mouse_down(from);
        stage.mouse_move(to(0.25));
        stage.mouse_move(to(0.5), Qt::ShiftModifier);
        CHECK(stage.position(kSlider) == Approx(0.775));
        // The last of the way counts too, if it comes with the button's release.
        stage.mouse_up(to(0.6));
        CHECK(stage.position(kSlider) == Approx(0.875));
        CHECK(rate_in(stage.commands()) == Approx(1.06));
        stage.mouse_move(to(0.0));
        CHECK(stage.commands().empty());
    }
    SECTION("goes to its centre with a double-click") {
        stage.engine.decks[0].rate = 1.5;
        stage.frames();
        CHECK(stage.position(kSlider) == 1.0);
        stage.click(kSlider);
        CHECK(stage.commands().empty());
        stage.double_click(kSlider);
        CHECK(stage.commands() == Commands{set_rate(0, 1.0)});
    }
    SECTION("moves the tempo that a nudge bends") {
        stage.activate(true);
        stage.item("deck1Faster").forceActiveFocus(Qt::TabFocusReason);
        const Key space{.key = Qt::Key_Space, .scan_code = 65};
        stage.key_down(space);
        CHECK(rate_in(stage.commands()) == Approx(1.02));
        stage.wheel(kSlider, 10);
        CHECK(rate_in(stage.commands()) == Approx(1.01 * 1.02));
        CHECK(stage.position(kSlider) == Approx(0.5 + (0.01 / 0.16)));
        stage.key_up(space);
        CHECK(rate_in(stage.commands()) == Approx(1.01));
    }
    SECTION("lets go when the deck empties") {
        stage.mouse_down(from);
        stage.mouse_move(to(0.25));
        stage.engine.decks[0] = {};
        stage.engine.decks[0].rate = 1.0;
        CHECK(stage.commands().empty());
        CHECK(!stage.window.enabled(kSlider));
        CHECK(stage.position(kSlider) == 0.5);
        stage.mouse_move(to(0.4));
        CHECK(stage.commands().empty());
        // What wasn't sent isn't sent to the next track.
        stage.load(0);
        CHECK(stage.commands().empty());
        CHECK(stage.window.enabled(kSlider));
    }
    SECTION("lets go when the engine goes") {
        stage.mouse_down(from);
        stage.mouse_move(to(0.25));
        CHECK(stage.window.until([&stage] { return !stage.window.enabled(kSlider); }));
        CHECK(stage.position(kSlider) == 0.5);
    }
    SECTION("forgets it in another session") {
        stage.mouse_down(from);
        stage.mouse_move(to(0.25));
        stage.window.made_up().connect(stage.engine.controls());
        CHECK(stage.position(kSlider) == 0.5);
        stage.mouse_move(to(0.4));
        CHECK(stage.commands().empty());
    }
}

TEST_CASE("Tempo: the wheel", "[ui]") {
    Stage stage;
    const auto turn = [&stage](QPoint angle, Qt::KeyboardModifiers modifiers) {
        const QPointF at = stage.place("deck1TempoSlider").center();
        QWheelEvent event{at,
                          stage.window.window().mapToGlobal(at),
                          QPoint{},
                          angle,
                          Qt::NoButton,
                          modifiers,
                          Qt::NoScrollPhase,
                          false};
        QCoreApplication::sendEvent(&stage.window.window(), &event);
        return rate_in(stage.commands());
    };
    // A touchpad's quarter of a click.
    CHECK(turn({0, 30}, Qt::NoModifier) == Approx(1.00025).epsilon(1e-9));
    // Some platforms turn it sideways with Shift.
    CHECK(turn({-120, 0}, Qt::ShiftModifier) == Approx(1.00015).epsilon(1e-9));
}

TEST_CASE("Tempo: a slider that waits for room in the ring", "[ui]") {
    Stage stage;
    for (std::size_t i = 0; i < ks::ipc::kCommandRingCapacity; ++i) {
        stage.click("deck1Play");
    }
    stage.wheel("deck2TempoSlider", 10);
    stage.frames();
    stage.wheel("deck2TempoSlider", 10);
    stage.frames();
    // Quietly, and it stands where the hand has put it.
    CHECK(stage.window.text("sessionLine").empty());
    CHECK(stage.position("deck2TempoSlider") == Approx(0.625));
    CHECK(stage.engine.read().size() == ks::ipc::kCommandRingCapacity);
    // Once there's room, the latest value goes, once.
    CHECK(rate_in(stage.commands()) == Approx(1.02));
}

TEST_CASE("Tempo: a slider moved just before the window is out of sight", "[ui]") {
    Stage stage;
    stage.wheel("deck1TempoSlider", 10);
    stage.window.window().hide();
    Commands commands;
    CHECK(stage.until([&] {
        commands = stage.engine.read();
        return !commands.empty();
    }));
    CHECK(rate_in(commands) == Approx(1.01));
}
