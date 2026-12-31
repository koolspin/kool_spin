// SPDX-License-Identifier: GPL-3.0-or-later
// The window's frame, its controls, and the engine's answers
// (specs/deck-views/spec.md requirements 1 to 6, 12 to 17, and 19 to 25), with a
// session that the test makes up.

#include <ks/client/controls.h>

#include <ks/analysis/results.h>
#include <ks/client/command.h>
#include <ks/client/snapshot.h>
#include <ks/ipc/analysis_segment.h>
#include <ks/ipc/command.h>
#include <ks/ipc/track_segment.h>
#include <ks/ui_model/colors.h>
#include <ks/ui_model/waveform.h>

#include "model_support.h"
#include "stage_support.h"
#include "waveform_support.h"
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <QColor>
#include <QCoreApplication>
#include <QEvent>
#include <QImage>
#include <QMetaObject>
#include <QMouseEvent>
#include <QObject>
#include <QPoint>
#include <QPointF>
#include <QQuickItem>
#include <QQuickWindow>
#include <QRectF>
#include <QVariant>
#include <QWheelEvent>
#include <Qt>
#include <QtGlobal>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace {

using Catch::Approx;
using ks::client::seek;
using ks::client::set_channel_cue;
using ks::client::set_crossfader_assign;
using ks::client::set_playing;
using ks::client::set_rate;
using ks::deck_views::test::ApplicationListener;
using ks::deck_views::test::Command;
using ks::deck_views::test::Key;
using ks::deck_views::test::real;
using ks::deck_views::test::Stage;
using ks::ipc::CommandType;
using Commands = std::vector<Command>;

/// What set_crossfader_assign() calls no side.
constexpr std::uint32_t kThru = 2;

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

TEST_CASE("Frame: a name in another script stays in its line", "[ui]") {
    Stage stage{2};
    const QRectF line = stage.place("deck1Name");
    // A character that the window's own font may not have, and whose font is
    // higher.
    stage.load(0, "\xE6\x9B\xB2.flac");
    stage.frames();
    CHECK(stage.window.text("deck1Name") == "\xE6\x9B\xB2.flac");
    CHECK(stage.place("deck1Name") == line);
    CHECK(line.bottom() <= stage.place("deck1State").top());
}

TEST_CASE("Frame: a field and the question have the window's colours", "[ui]") {
    Stage stage;
    const auto name = [](ks::ui_model::Color color) {
        return QColor{color.red, color.green, color.blue}.name().toStdString();
    };
    const auto at = [&stage](QPointF point) {
        return stage.picture().pixelColor(point.toPoint()).name().toStdString();
    };
    const QRectF field = stage.place("deck1Path");
    CHECK(at(field.center()) == name(ks::ui_model::kPanelColor));

    // So that closing asks.
    stage.engine.decks[0].playing = true;
    stage.frames();
    stage.window.close();
    REQUIRE(stage.until([&stage] { return stage.window.visible("closeStop"); }));
    // Its buttons' edges, and between them. It fades in.
    const QRectF keep = stage.place("closeKeep");
    const QRectF stop = stage.place("closeStop");
    const double middle = keep.center().y();
    const auto shows = [&](double x, ks::ui_model::Color color) {
        return stage.until([&] { return at({x, middle}) == name(color); });
    };
    CHECK(shows((keep.right() + stop.left()) / 2.0, ks::ui_model::kPanelColor));
    CHECK(shows(keep.left() + 4.0, ks::ui_model::kLitButtonColor));
    CHECK(shows(stop.left() + 4.0, ks::ui_model::kButtonColor));
    stage.type({.key = Qt::Key_Escape, .scan_code = 9});
    CHECK(stage.until([&stage] { return !stage.window.visible("closeStop"); }));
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
    SECTION("until the mouse takes it") {
        // A press of the mouse gives the keys back to the window.
        stage.key_down(space);
        stage.mouse_down("deck1Cue");
        CHECK(stage.commands() == Commands{set_playing(0, true), set_playing(0, false),
                                           seek(0, 0.0), set_playing(0, true)});
        stage.key_up(space);
        CHECK(stage.commands().empty());
        stage.mouse_up("deck1Cue");
        CHECK(stage.commands() == Commands{set_playing(0, false), seek(0, 0.0)});
    }
    SECTION("not while the mouse holds it") {
        stage.mouse_down("deck1Cue");
        CHECK(stage.commands() == Commands{set_playing(0, true)});
        focus("deck1Cue");
        stage.type(space);
        CHECK(stage.commands().empty());
        stage.mouse_up("deck1Cue");
        CHECK(stage.commands() == Commands{set_playing(0, false), seek(0, 0.0)});
    }
}

TEST_CASE("Keys: a control that's disabled while it has the focus", "[ui]") {
    Stage stage;
    stage.activate(true);
    const Key cue{.key = Qt::Key_A, .scan_code = 38};
    stage.item("showTwo").forceActiveFocus(Qt::TabFocusReason);
    REQUIRE(stage.item("showTwo").hasActiveFocus());

    SECTION("by a key") {
        stage.type({.key = Qt::Key_X, .scan_code = 53});
        CHECK(stage.commands() == Commands{set_playing(2, true)});
        REQUIRE(!stage.window.enabled("showTwo"));
        stage.type(cue);
        CHECK(stage.commands() ==
              Commands{set_playing(0, true), set_playing(0, false), seek(0, 0.0)});
    }
    SECTION("while a key holds CUE") {
        stage.key_down(cue);
        CHECK(stage.commands() == Commands{set_playing(0, true)});
        stage.engine.decks[2].playing = true;
        stage.frames();
        REQUIRE(!stage.window.enabled("showTwo"));
        stage.key_up(cue);
        CHECK(stage.commands() == Commands{set_playing(0, false), seek(0, 0.0)});
    }
    SECTION("while the window isn't the active one") {
        stage.activate(false);
        stage.engine.decks[2].playing = true;
        stage.frames();
        REQUIRE(!stage.window.enabled("showTwo"));
        stage.activate(true);
        stage.type(cue);
        CHECK(stage.commands() ==
              Commands{set_playing(0, true), set_playing(0, false), seek(0, 0.0)});
    }
    SECTION("while the question about closing is open") {
        stage.engine.decks[0].playing = true;
        stage.frames();
        stage.window.close();
        REQUIRE(stage.until([&stage] { return stage.window.visible("closeKeep"); }));
        stage.engine.decks[2].playing = true;
        stage.frames();
        REQUIRE(!stage.window.enabled("showTwo"));
        // It keeps the keys.
        CHECK(stage.item("closeKeep").hasActiveFocus());
        stage.type({.key = Qt::Key_Escape, .scan_code = 9});
        REQUIRE(stage.until([&stage] { return !stage.window.visible("closeKeep"); }));
        stage.type({.key = Qt::Key_S, .scan_code = 39});
        CHECK(stage.commands() == Commands{set_playing(0, false)});
    }
}

TEST_CASE("Keys: a field keeps them", "[ui]") {
    Stage stage;
    stage.activate(true);
    QQuickItem& field = stage.item("deck2Path");
    field.setProperty("text", "/music/a track.wav");
    stage.click("deck2Path");
    REQUIRE(field.hasActiveFocus());

    SECTION("when it's pressed again, and so its selection") {
        QMetaObject::invokeMethod(&field, "selectAll");
        const QPointF at = stage.place("deck2Path").center();
        // The right button, which leaves a selection alone.
        QMouseEvent press{QEvent::MouseButtonPress,
                          at,
                          stage.window.window().mapToGlobal(at),
                          Qt::RightButton,
                          Qt::RightButton,
                          Qt::NoModifier};
        QCoreApplication::sendEvent(&stage.window.window(), &press);
        CHECK(field.hasActiveFocus());
        CHECK(field.property("selectedText").toString() == "/music/a track.wav");
    }
    SECTION("while another window is the active one") {
        stage.activate(false);
        stage.activate(true);
        CHECK(field.hasActiveFocus());
    }
    SECTION("but not when nothing in particular is clicked") {
        stage.click("sessionLine");
        CHECK(!field.hasActiveFocus());
        stage.type({.key = Qt::Key_S, .scan_code = 39});
        CHECK(stage.commands() == Commands{set_playing(0, true)});
    }
}

TEST_CASE("Controls: what the mouse holds is let go", "[ui]") {
    Stage stage;
    stage.activate(true);
    // So that closing asks.
    stage.engine.decks[3].playing = true;
    stage.frames();
    const QPointF from = stage.place("deck1TempoSlider").center();
    const bool slider = GENERATE(true, false);
    const bool asked = GENERATE(true, false);
    CAPTURE(slider, asked);
    stage.mouse_down(slider ? from : stage.place("deck1Slower").center());
    CHECK(stage.commands() == (slider ? Commands{} : Commands{set_rate(0, 0.98)}));
    if (asked) {
        stage.window.close();
        REQUIRE(stage.until([&stage] { return stage.window.visible("closeKeep"); }));
    } else {
        stage.activate(false);
    }
    CHECK(stage.commands() == (slider ? Commands{} : Commands{set_rate(0, 1.0)}));
    CHECK(!stage.property("deck1Slower", "held").toBool());
    stage.mouse_move(from + stage.way("deck1TempoSlider", 0.25));
    stage.mouse_up(from);
    CHECK(stage.commands().empty());
    CHECK(stage.position("deck1TempoSlider") == 0.5);
}

TEST_CASE("Keys: held whatever happens meanwhile", "[ui]") {
    Stage stage;
    stage.activate(true);
    const Key cue{.key = Qt::Key_A, .scan_code = 38};
    const Key faster{.key = Qt::Key_W, .scan_code = 25};

    SECTION("CUE while a field takes the focus") {
        stage.key_down(cue);
        CHECK(stage.commands() == Commands{set_playing(0, true)});
        stage.item("deck2Path").forceActiveFocus(Qt::TabFocusReason);
        stage.key_up(cue);
        CHECK(stage.commands() == Commands{set_playing(0, false), seek(0, 0.0)});
        // The field has the next one.
        stage.type(cue);
        CHECK(stage.commands().empty());
    }
    SECTION("a nudge let go with Ctrl") {
        stage.key_down(faster, Qt::ShiftModifier);
        CHECK(stage.commands() == Commands{set_rate(0, 1.04)});
        stage.key_up(faster, Qt::ControlModifier);
        CHECK(stage.commands() == Commands{set_rate(0, 1.0)});
    }
    SECTION("CUE of a deck that's hidden") {
        const Key third{.key = Qt::Key_Z, .scan_code = 52};
        stage.key_down(third);
        stage.click("showTwo");
        CHECK(!stage.window.visible("deck3Panel"));
        stage.key_up(third);
        CHECK(stage.commands() ==
              Commands{set_playing(2, true), set_playing(2, false), seek(2, 0.0)});
        // It has no keys now.
        stage.type(third);
        CHECK(stage.commands().empty());
    }
    SECTION("while a button has the focus") {
        stage.item("deck2Play").forceActiveFocus(Qt::TabFocusReason);
        stage.type(cue);
        CHECK(stage.commands() ==
              Commands{set_playing(0, true), set_playing(0, false), seek(0, 0.0)});
    }
}

TEST_CASE("Keys: what can't work does nothing", "[ui]") {
    const Key to_b{.key = Qt::Key_N, .scan_code = 57};
    const Key centre{.key = Qt::Key_B, .scan_code = 56};
    const Key phones{.key = Qt::Key_D, .scan_code = 40};
    const Key cue{.key = Qt::Key_A, .scan_code = 38};
    const Key faster{.key = Qt::Key_W, .scan_code = 25};

    SECTION("without a ring") {
        Stage stage{4, false};
        stage.engine.mixer.crossfader = 0.75;
        stage.frames();
        for (const Key& key : {to_b, centre, phones, cue, faster}) {
            stage.type(key);
        }
        CHECK(stage.position("crossfader") == 0.75);
        CHECK(!stage.lit("deck1Phones"));
        CHECK(stage.commands().empty());
    }
    SECTION("on an empty deck, but for the mixer") {
        Stage stage{0};
        for (const Key& key : {cue, faster}) {
            stage.type(key);
        }
        CHECK(stage.commands().empty());
        stage.type(phones);
        CHECK(stage.commands() == Commands{set_channel_cue(0, true)});
    }
    SECTION("with a key that isn't ours") {
        Stage stage;
        for (const Qt::Key key : {Qt::Key_1, Qt::Key_Return, Qt::Key_Shift, Qt::Key_unknown}) {
            stage.type({.key = key, .scan_code = 10});
        }
        CHECK(stage.commands().empty());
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

TEST_CASE("Mixer: it works without a track", "[ui]") {
    Stage stage{0};
    stage.click("showFour");
    stage.click("deck4Phones");
    CHECK(stage.lit("deck4Phones"));
    stage.click("deck3SideThru");
    CHECK(stage.lit("deck3SideThru"));
    CHECK(!stage.lit("deck3SideA"));
    CHECK(stage.commands() == Commands{set_channel_cue(3, true), set_crossfader_assign(2, kThru)});
    CHECK(stage.lit("deck4Phones"));
    CHECK(stage.lit("deck3SideThru"));
}

TEST_CASE("Mixer: one command per frame for each slider", "[ui]") {
    Stage stage;
    for (const char* const name : {"cueMix", "crossfader", "deck2Trim"}) {
        for (int i = 0; i < 5; ++i) {
            stage.wheel(name, 1);
        }
    }
    CHECK(stage.window.text("deck2TrimText") == "+2.5 dB");
    const Commands commands = stage.commands();
    CAPTURE(commands);
    REQUIRE(commands.size() == 3);
    CHECK(commands[0].type == CommandType::SetTrim);
    CHECK(commands[0].target == 1);
    CHECK(real(commands[0]) == Approx(2.5));
    CHECK(commands[1].type == CommandType::SetCueMix);
    CHECK(real(commands[1]) == Approx(0.1));
    CHECK(commands[2].type == CommandType::SetCrossfader);
    CHECK(real(commands[2]) == Approx(0.6));
}

TEST_CASE("Mixer: a button that doesn't fit into the ring", "[ui]") {
    Stage stage;
    for (std::size_t i = 0; i < ks::ipc::kCommandRingCapacity; ++i) {
        stage.click("deck1Play");
    }
    stage.click("deck2Phones");
    CHECK(stage.window.text("sessionLine") ==
          "Can't switch the headphones of deck 2: the ring is full");
    CHECK(!stage.lit("deck2Phones"));
    stage.click("deck2SideA");
    CHECK(stage.window.text("sessionLine") ==
          "Can't change the crossfader's side of deck 2: the ring is full");
    CHECK(stage.lit("deck2SideB"));
}

TEST_CASE("Mixer: what isn't answered", "[ui]") {
    Stage stage;
    stage.click("deck1Phones");
    stage.click("deck1SideB");
    const QPointF from = stage.place("mainLevel").center();
    stage.mouse_down(from);
    stage.mouse_move(from + stage.way("mainLevel", -0.5));
    CHECK(stage.position("mainLevel") == Approx(0.5));

    SECTION("is forgotten once the engine has gone") {
        CHECK(stage.window.until([&stage] { return !stage.window.enabled("mainLevel"); }));
        CHECK(!stage.window.enabled("deck1Phones"));
        // A press does nothing.
        stage.click("deck1Phones");
    }
    SECTION("is forgotten in another session") {
        stage.window.made_up().connect(stage.engine.controls());
        CHECK(stage.window.enabled("deck1Phones"));
    }
    CHECK(!stage.lit("deck1Phones"));
    CHECK(stage.lit("deck1SideA"));
    CHECK(stage.position("mainLevel") == 1.0);
}

TEST_CASE("Mixer: it fits into the smallest window", "[ui]") {
    const int shown = GENERATE(2, 4);
    CAPTURE(shown);
    Stage stage{static_cast<std::size_t>(shown)};
    stage.window.window().resize(1'152, 720);
    for (ks::client::ChannelInfo& channel : stage.engine.channels) {
        channel.trim_db = -12.0;
    }
    stage.frames();
    const auto check = [&stage](const std::string& around, const std::vector<std::string>& names) {
        const QRectF outer = stage.place(around);
        std::vector<std::pair<std::string, QRectF>> places;
        for (const std::string& name : names) {
            const QRectF place = stage.place(name);
            CAPTURE(name);
            CHECK(outer.contains(place));
            for (const auto& [other, taken] : places) {
                CAPTURE(other);
                CHECK(!place.intersects(taken));
            }
            places.emplace_back(name, place);
        }
    };
    check("deck1Panel", {"deck1Name", "deck1PanelTempo", "deck1State", "deck1Position", "deck1Left",
                         "deck1Length", "deck1Overview", "deck1Cue", "deck1TempoSlider",
                         "deck1Fader", "deck1Trim", "deck1TrimText", "deck1Phones", "deck1SideA",
                         "deck1SideThru", "deck1SideB"});
    check("mixerStrip", {"mainLevel", "mainLevelText", "headphoneLevel", "headphoneLevelText",
                         "cueMix", "crossfader"});
    // All of the values can be read.
    CHECK(stage.window.text("deck1TrimText") == "-12.0 dB");
    for (const char* const name : {"deck1TrimText", "mainLevelText", "headphoneLevelText"}) {
        CAPTURE(name);
        CHECK(!stage.property(name, "truncated").toBool());
    }
    CHECK(stage.property("deck1Fader", "travel").toDouble() >= 60.0);
    if (qEnvironmentVariableIsSet("KS_SAVE_PICTURES")) {
        stage.analyze(0, {.low = 200, .mid = 100, .high = 50});
        stage.engine.decks[0].position = 220'500.0;
        stage.engine.decks[0].cue = 88'200.0;
        CHECK(stage.picture().width() == 1'152);
    }
}

TEST_CASE("Overview: the picture is the track's", "[ui]") {
    Stage stage{2};
    const auto pictures = [&stage] { return stage.property("deck1Overview", "pictures").toInt(); };
    const auto has = [&stage] { return stage.property("deck1Overview", "has_picture").toBool(); };
    CHECK(!has());
    CHECK(pictures() == 0);
    // Silence, but for its second half.
    ks::analysis::Analysis analysis = ks::waveforms::test::make_analysis(441'000, 44'100);
    std::vector<ks::ipc::WaveformPoint>& points = analysis.waveform.points;
    std::fill(points.begin() + static_cast<std::ptrdiff_t>(points.size() / 2), points.end(),
              ks::ipc::WaveformPoint{.low = 64, .mid = 0, .high = 0});
    stage.window.made_up().set_waveform(1, std::make_shared<const ks::ui_model::TrackWaveform>(
                                               ks::ui_model::make_waveform(analysis, 44'100)));
    stage.frames();
    CHECK(has());
    CHECK(pictures() == 1);

    SECTION("each part of it in its place and as high as in the row") {
        const QImage image = stage.picture();
        const QRectF place = stage.place("deck1Overview");
        const auto at = [&](double along, double from_middle) {
            const QPointF point{place.left() + (along * place.width()),
                                place.center().y() + (from_middle * place.height() / 2.0)};
            return image.pixelColor(point.toPoint()).name().toStdString();
        };
        const auto name = [](ks::ui_model::Color color) {
            return QColor{color.red, color.green, color.blue}.name().toStdString();
        };
        const std::string low = name(ks::ui_model::kLowBandColor);
        const std::string background = name(ks::ui_model::kRowColor);
        CHECK(at(0.48, 0.0) == background);
        CHECK(at(0.52, 0.0) == low);
        // The square root of 64 / 255 is half.
        CHECK(at(0.75, -0.4) == low);
        CHECK(at(0.75, 0.4) == low);
        CHECK(at(0.75, -0.6) == background);
        CHECK(at(0.75, 0.6) == background);
    }
    SECTION("and goes with it") {
        stage.load(0);
        stage.engine.decks[0].track_id = 9;
        stage.frames();
        CHECK(!has());
        CHECK(stage.window.visible("deck1OverviewPosition"));
        // The first one, back again.
        stage.load(0);
        stage.frames();
        CHECK(has());
        CHECK(pictures() == 2);
    }
    SECTION("and needs a length") {
        stage.engine.decks[0].complete = false;
        stage.engine.decks[0].track_frames = ks::ipc::kMaxTrackFrames;
        stage.frames();
        CHECK(!has());
    }
}

TEST_CASE("Overview: the lines move by whole pixels", "[ui]") {
    Stage stage{1};
    const double width = stage.place("deck1Overview").width();
    REQUIRE(width > 200.0);
    const double frames_per_pixel = 441'000.0 / width;
    int moves = 0;
    QObject::connect(stage.item("deck1Overview").findChild<QQuickItem*>("deck1OverviewPosition"),
                     &QQuickItem::xChanged, &stage.window.window(), [&moves] { ++moves; });
    // 5 pixels, in 50 steps.
    for (int step = 1; step <= 50; ++step) {
        stage.engine.decks[0].position = step * frames_per_pixel / 10.0;
        stage.frames(1);
    }
    stage.frames();
    CHECK(moves == 5);
    CHECK(stage.property("deck1Overview", "position_x").toDouble() == 5.0);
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
