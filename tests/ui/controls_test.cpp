// SPDX-License-Identifier: GPL-3.0-or-later
// The window's controls and the engine's answers (specs/deck-views/spec.md
// requirement 22), with a session that the test makes up.

#include <ks/client/controls.h>

#include <ks/client/command.h>
#include <ks/ipc/command.h>

#include "model_support.h"
#include "stage_support.h"
#include <catch2/catch_test_macros.hpp>

#include <cstddef>
#include <memory>
#include <vector>

namespace {

using ks::client::set_playing;
using ks::deck_views::test::ApplicationListener;
using ks::deck_views::test::Command;
using ks::deck_views::test::Stage;
using Commands = std::vector<Command>;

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

TEST_CASE("Controls: PLAY after a supervisor crash", "[ui]") {
    Stage stage;
    stage.click("deck1Play");
    stage.window.made_up().lose();
    // The ring still works, so what was sent still counts.
    CHECK(stage.window.text("deck1Play") == "Pause");
    stage.click("deck1Play");
    CHECK(stage.commands() == Commands{set_playing(0, true), set_playing(0, false)});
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
