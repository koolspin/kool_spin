// SPDX-License-Identifier: GPL-3.0-or-later
// Acceptance tests for specs/deck-views/spec.md: the window's panels, mixer, and
// keys, with a session that the test makes up. What the items are called, and
// what properties the tests read, is in stage_support.h.

#include <ks/client/command.h>
#include <ks/client/snapshot.h>
#include <ks/ipc/analysis_segment.h>
#include <ks/ipc/command.h>
#include <ks/ipc/state.h>
#include <ks/ipc/track_segment.h>
#include <ks/ui_model/colors.h>
#include <ks/ui_model/text.h>

#include "model_support.h"
#include "stage_support.h"
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <QColor>
#include <QImage>
#include <QPointF>
#include <QQuickItem>
#include <QQuickWindow>
#include <QRectF>
#include <Qt>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace {

// CHECK(!x) rather than CHECK(!x), whose flags clang-tidy takes for a value
// out of range (optin.core.EnumCastOutOfRange).

using namespace ks::deck_views::test;
using Catch::Approx;
using ks::client::seek;
using ks::client::set_channel_cue;
using ks::client::set_crossfader;
using ks::client::set_crossfader_assign;
using ks::client::set_cue_point;
using ks::client::set_playing;
using ks::client::set_rate;
using ks::client::set_trim;
using ks::client::Side;
using ks::ipc::kStateDecks;
using Commands = std::vector<Command>;

/// The buttons of a deck's transport.
constexpr std::array<std::string_view, 5> kTransport{"Cue", "Play", "Slower", "Faster",
                                                     "TempoSlider"};
/// The mixer's controls for a channel.
constexpr std::array<std::string_view, 6> kChannel{"Fader", "Trim",     "Phones",
                                                   "SideA", "SideThru", "SideB"};
constexpr std::array<std::string_view, 4> kStrip{"crossfader", "mainLevel", "headphoneLevel",
                                                 "cueMix"};

/// Drags the slider called `name` by `part` of its travel, in a few steps.
void drag(Stage& stage, std::string_view name, double part,
          Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
    const QPointF from = stage.place(name).center();
    const QPointF way = stage.way(name, part);
    stage.mouse_down(from, modifiers);
    for (int step = 1; step <= 4; ++step) {
        stage.mouse_move(from + (way * step / 4.0), modifiers);
    }
    stage.mouse_up(from + way, modifiers);
}

/// The one command in `commands`, if it's of this type and for this target: its
/// real value.
double value_of(const Commands& commands, ks::ipc::CommandType type, std::uint32_t target) {
    CAPTURE(commands);
    REQUIRE(commands.size() == 1);
    REQUIRE(commands.front().type == type);
    REQUIRE(commands.front().target == target);
    return real(commands.front());
}

/// How much light the pixel at `at` gives, of 765.
int light(const QImage& image, QPointF at) {
    const QColor color = image.pixelColor(at.toPoint());
    return color.red() + color.green() + color.blue();
}

/// What can be worked, or read, with `shown` decks and `crowded` with texts. Texts
/// are cut short, not drawn over others.
std::vector<std::string> items(int shown, bool crowded) {
    std::vector<std::string> names{"outputText", "showTwo", "showFour", "mainLevelText",
                                   "headphoneLevelText"};
    names.insert(names.end(), kStrip.begin(), kStrip.end());
    if (crowded) {
        names.emplace_back("sessionLine");
    }
    for (std::size_t deck = 0; deck < kStateDecks; ++deck) {
        for (const std::string_view what : {"Path", "Load"}) {
            names.push_back(named(deck, what));
        }
        if (std::cmp_greater_equal(deck, shown)) {
            continue;
        }
        for (const std::string_view what : {"Overview", "Name", "PanelTempo", "Position", "Left",
                                            "Length", "State", "Rate", "TrimText"}) {
            names.push_back(named(deck, what));
        }
        for (const std::string_view what : kTransport) {
            names.push_back(named(deck, what));
        }
        for (const std::string_view what : kChannel) {
            names.push_back(named(deck, what));
        }
    }
    return names;
}

CATCH_REGISTER_LISTENER(ApplicationListener)

} // namespace

TEST_CASE("Panels: every control", "[ui][deck-views]") {
    Stage stage;
    // Tracks on 3 and 4 show all of them.
    REQUIRE(stage.property("waveforms", "decks").toInt() == 4);

    SECTION("the transport, by mouse") {
        for (std::uint32_t deck = 0; deck < kStateDecks; ++deck) {
            CAPTURE(deck);
            const auto name = [deck](std::string_view what) { return named(deck, what); };
            ks::client::DeckInfo& state = std::span{stage.engine.decks}[deck];

            CHECK(stage.lit(name("Cue")));
            CHECK(!stage.lit(name("Play")));
            stage.click(name("Play"));
            CHECK(stage.commands() == Commands{set_playing(deck, true)});
            CHECK(stage.lit(name("Play")));
            CHECK(!stage.lit(name("Cue")));
            CHECK(stage.window.text(name("State")) == "playing");

            state.position = 100'000.0;
            stage.frames();
            stage.mouse_down(name("Cue"));
            CHECK(stage.commands() == Commands{set_playing(deck, false), seek(deck, 0.0)});
            stage.mouse_up(name("Cue"));
            CHECK(stage.commands().empty());

            // Somewhere else, and then held.
            state.position = 88'200.0;
            stage.frames();
            CHECK(!stage.lit(name("Cue")));
            stage.click(name("Cue"));
            CHECK(stage.commands() == Commands{set_cue_point(deck, 88'200.0)});
            stage.mouse_down(name("Cue"));
            CHECK(stage.commands() == Commands{set_playing(deck, true)});
            CHECK(stage.lit(name("Cue")));
            CHECK(!stage.lit(name("Play")));
            stage.mouse_up(name("Cue"));
            CHECK(stage.commands() == Commands{set_playing(deck, false), seek(deck, 88'200.0)});

            // The nudges, and with Shift, which is let go before the button is.
            for (const auto& [button, modifiers, rate] :
                 {std::tuple{"Slower", Qt::NoModifier, 0.98},
                  std::tuple{"Faster", Qt::NoModifier, 1.02},
                  std::tuple{"Slower", Qt::ShiftModifier, 0.96},
                  std::tuple{"Faster", Qt::ShiftModifier, 1.04}}) {
                CAPTURE(button, rate);
                stage.mouse_down(name(button), modifiers);
                CHECK(value_of(stage.commands(), ks::ipc::CommandType::SetRate, deck) ==
                      Approx(rate).epsilon(1e-9));
                CHECK(stage.position(name("TempoSlider")) == Approx(0.5));
                CHECK(stage.window.text(name("Rate")) == ks::ui_model::rate_text(rate));
                stage.mouse_up(name(button));
                CHECK(stage.commands() == Commands{set_rate(deck, 1.0)});
            }
        }
    }

    SECTION("a quick second press, which the platform calls a double-click") {
        stage.double_click("deck1Play");
        CHECK(stage.commands() == Commands{set_playing(0, true), set_playing(0, false)});
        stage.double_click("deck1Cue");
        CHECK(stage.commands() == Commands{set_playing(0, true), set_playing(0, false),
                                           seek(0, 0.0), set_playing(0, true),
                                           set_playing(0, false), seek(0, 0.0)});
        stage.double_click("deck1Phones");
        CHECK(stage.commands() == Commands{set_channel_cue(0, true), set_channel_cue(0, false)});
    }

    SECTION("the sliders, by mouse") {
        using enum ks::ipc::CommandType;
        for (std::uint32_t deck = 0; deck < kStateDecks; ++deck) {
            CAPTURE(deck);
            drag(stage, named(deck, "TempoSlider"), 0.25);
            CHECK(value_of(stage.commands(), SetRate, deck) == Approx(1.04).margin(0.001));
            CHECK(stage.position(named(deck, "TempoSlider")) == Approx(0.75).margin(0.01));
            drag(stage, named(deck, "Fader"), -0.5);
            CHECK(value_of(stage.commands(), SetFader, deck) == Approx(0.5).margin(0.02));
            CHECK(stage.position(named(deck, "Fader")) == Approx(0.5).margin(0.02));
            drag(stage, named(deck, "Trim"), 0.25);
            CHECK(value_of(stage.commands(), SetTrim, deck) == Approx(6.0).margin(0.5));
        }
        drag(stage, "crossfader", -0.25);
        CHECK(value_of(stage.commands(), SetCrossfader, 0) == Approx(0.25).margin(0.01));
        drag(stage, "mainLevel", -0.5);
        CHECK(value_of(stage.commands(), SetMainLevel, 0) == Approx(-12.04).margin(0.5));
        drag(stage, "headphoneLevel", -0.25);
        CHECK(value_of(stage.commands(), SetHeadphoneLevel, 0) == Approx(-5.0).margin(0.5));
        drag(stage, "cueMix", 0.5);
        CHECK(value_of(stage.commands(), SetCueMix, 0) == Approx(0.5).margin(0.01));
        // A tenth, with Shift.
        drag(stage, "crossfader", 0.25, Qt::ShiftModifier);
        CHECK(value_of(stage.commands(), SetCrossfader, 0) == Approx(0.275).margin(0.01));
    }

    SECTION("a slider in the hand, frame by frame") {
        const QPointF from = stage.place("crossfader").center();
        stage.mouse_down(from);
        CHECK(stage.commands().empty());
        stage.mouse_move(from + stage.way("crossfader", 0.1));
        CHECK(value_of(stage.commands(), ks::ipc::CommandType::SetCrossfader, 0) ==
              Approx(0.6).margin(0.01));
        // Another client moves it, which the hand doesn't feel.
        stage.engine.mixer.crossfader = 0.0;
        stage.frames(5);
        CHECK(stage.position("crossfader") == Approx(0.6).margin(0.01));
        stage.mouse_up(from + stage.way("crossfader", 0.1));
        stage.frames();
        CHECK(stage.position("crossfader") == 0.0);
        CHECK(stage.commands().empty());
    }

    SECTION("the wheel and the double-click") {
        using enum ks::ipc::CommandType;
        stage.wheel("deck2TempoSlider", 1);
        CHECK(value_of(stage.commands(), SetRate, 1) == Approx(1.001).epsilon(1e-9));
        stage.wheel("deck2TempoSlider", -1, Qt::ShiftModifier);
        CHECK(value_of(stage.commands(), SetRate, 1) == Approx(1.0009).epsilon(1e-9));
        stage.wheel("deck3Trim", -1);
        CHECK(value_of(stage.commands(), SetTrim, 2) == Approx(-0.5).epsilon(1e-9));
        stage.wheel("deck4Fader", -1);
        CHECK(value_of(stage.commands(), SetFader, 3) == Approx(0.98).epsilon(1e-9));
        stage.wheel("crossfader", 1);
        CHECK(value_of(stage.commands(), SetCrossfader, 0) == Approx(0.52).epsilon(1e-9));

        stage.double_click("deck2TempoSlider");
        CHECK(stage.commands() == Commands{set_rate(1, 1.0)});
        stage.double_click("deck3Trim");
        CHECK(stage.commands() == Commands{set_trim(2, 0.0)});
        stage.double_click("crossfader");
        CHECK(stage.commands() == Commands{set_crossfader(0.5)});
        stage.double_click("deck4Fader");
        stage.double_click("mainLevel");
        CHECK(stage.commands().empty());
    }

    SECTION("the headphones and the sides") {
        for (std::uint32_t deck = 0; deck < kStateDecks; ++deck) {
            CAPTURE(deck);
            CHECK(!stage.lit(named(deck, "Phones")));
            stage.click(named(deck, "Phones"));
            CHECK(stage.commands() == Commands{set_channel_cue(deck, true)});
            CHECK(stage.lit(named(deck, "Phones")));
            stage.click(named(deck, "Phones"));
            CHECK(stage.commands() == Commands{set_channel_cue(deck, false)});
            CHECK(!stage.lit(named(deck, "Phones")));

            // It starts on A or on B, and ends there.
            CHECK(stage.lit(named(deck, "SideA")) == (deck % 2 == 0));
            CHECK(stage.lit(named(deck, "SideB")) == (deck % 2 == 1));
            for (const auto& [button, side] :
                 {std::pair{"SideThru", 2U}, std::pair{"SideB", 1U}, std::pair{"SideA", 0U}}) {
                CAPTURE(button);
                stage.click(named(deck, button));
                CHECK(stage.commands() == Commands{set_crossfader_assign(deck, side)});
                CHECK(stage.lit(named(deck, "SideA")) == (side == 0));
                CHECK(stage.lit(named(deck, "SideB")) == (side == 1));
                CHECK(stage.lit(named(deck, "SideThru")) == (side == 2));
            }
        }
    }

    SECTION("by key") {
        // X11's codes, and macOS's: a virtual key alone, which is 0 for A.
        const bool mac = GENERATE(false, true);
        CAPTURE(mac);
        const auto key = [mac](Qt::Key which, quint32 place) {
            return mac ? Key{.key = which, .scan_code = 0, .virtual_key = place - 38}
                       : Key{.key = which,
                             .scan_code = place,
                             .virtual_key = static_cast<quint32>(which)};
        };
        struct DeckKeys {
            Key cue, play, phones, slower, faster;
        };
        const std::array<DeckKeys, kStateDecks> all{DeckKeys{.cue = key(Qt::Key_A, 38),
                                                             .play = key(Qt::Key_S, 39),
                                                             .phones = key(Qt::Key_D, 40),
                                                             .slower = key(Qt::Key_Q, 50),
                                                             .faster = key(Qt::Key_W, 51)},
                                                    DeckKeys{.cue = key(Qt::Key_K, 45),
                                                             .play = key(Qt::Key_L, 46),
                                                             .phones = key(Qt::Key_J, 44),
                                                             .slower = key(Qt::Key_O, 58),
                                                             .faster = key(Qt::Key_P, 59)},
                                                    DeckKeys{.cue = key(Qt::Key_Z, 52),
                                                             .play = key(Qt::Key_X, 53),
                                                             .phones = key(Qt::Key_C, 54),
                                                             .slower = key(Qt::Key_E, 60),
                                                             .faster = key(Qt::Key_R, 61)},
                                                    DeckKeys{.cue = key(Qt::Key_Comma, 70),
                                                             .play = key(Qt::Key_Period, 71),
                                                             .phones = key(Qt::Key_M, 72),
                                                             .slower = key(Qt::Key_U, 73),
                                                             .faster = key(Qt::Key_I, 74)}};
        std::uint32_t deck = 0;
        for (const DeckKeys& keys : all) {
            CAPTURE(deck);
            stage.key_down(keys.cue);
            CHECK(stage.commands() == Commands{set_playing(deck, true)});
            // The keyboard's repeats: X11 lets it go and presses it again.
            stage.key_up(keys.cue, Qt::NoModifier, true);
            stage.key_down(keys.cue, Qt::NoModifier, true);
            CHECK(stage.commands().empty());
            stage.key_up(keys.cue);
            CHECK(stage.commands() == Commands{set_playing(deck, false), seek(deck, 0.0)});

            stage.type(keys.play);
            CHECK(stage.commands() == Commands{set_playing(deck, true)});
            stage.type(keys.play);
            CHECK(stage.commands() == Commands{set_playing(deck, false)});
            stage.type(keys.phones, Qt::ShiftModifier);
            CHECK(stage.commands() == Commands{set_channel_cue(deck, true)});

            for (const auto& [nudge, modifiers, rate] :
                 {std::tuple{keys.slower, Qt::NoModifier, 0.98},
                  std::tuple{keys.faster, Qt::NoModifier, 1.02},
                  std::tuple{keys.slower, Qt::ShiftModifier, 0.96},
                  std::tuple{keys.faster, Qt::ShiftModifier, 1.04}}) {
                CAPTURE(rate);
                stage.key_down(nudge, modifiers);
                CHECK(value_of(stage.commands(), ks::ipc::CommandType::SetRate, deck) ==
                      Approx(rate).epsilon(1e-9));
                stage.key_up(nudge);
                CHECK(stage.commands() == Commands{set_rate(deck, 1.0)});
            }
            ++deck;
        }

        // `,` with Shift is `<`, and still the same key.
        const Key comma = all[3].cue;
        Key less = comma;
        less.key = Qt::Key_Less;
        less.virtual_key = mac ? comma.virtual_key : static_cast<quint32>(Qt::Key_Less);
        stage.key_down(comma);
        CHECK(stage.commands() == Commands{set_playing(3, true)});
        stage.key_up(less, Qt::ShiftModifier);
        CHECK(stage.commands() == Commands{set_playing(3, false), seek(3, 0.0)});

        // The crossfader repeats.
        const Key to_a = key(Qt::Key_V, 80);
        stage.key_down(to_a);
        CHECK(value_of(stage.commands(), ks::ipc::CommandType::SetCrossfader, 0) ==
              Approx(0.45).epsilon(1e-9));
        stage.key_down(to_a, Qt::NoModifier, true);
        CHECK(value_of(stage.commands(), ks::ipc::CommandType::SetCrossfader, 0) ==
              Approx(0.4).epsilon(1e-9));
        stage.key_up(to_a);
        stage.type(key(Qt::Key_B, 81));
        CHECK(stage.commands() == Commands{set_crossfader(0.5)});
        stage.type(key(Qt::Key_N, 82));
        CHECK(value_of(stage.commands(), ks::ipc::CommandType::SetCrossfader, 0) ==
              Approx(0.55).epsilon(1e-9));
        // The zoom isn't the engine's.
        const int span = stage.property("waveforms", "span").toInt();
        stage.type(key(Qt::Key_Plus, 83), Qt::ShiftModifier);
        CHECK(stage.property("waveforms", "span").toInt() < span);
        stage.type(key(Qt::Key_Minus, 84));
        CHECK(stage.property("waveforms", "span").toInt() == span);
        CHECK(stage.commands().empty());
    }

    SECTION("what the engine says, wherever it comes from") {
        ks::client::DeckInfo& deck = stage.engine.decks[1];
        deck.playing = true;
        deck.position = 44'100.0 * 2.5;
        deck.rate = 1.04;
        stage.engine.channels[1] = {
            .trim_db = -6.0, .fader = 0.25, .side = Side::Thru, .cue = true};
        stage.engine.mixer.crossfader = 0.75;
        stage.engine.mixer.main_level_db = -40.0 * std::log10(2.0);
        stage.engine.mixer.headphone_level_db = -40.0;
        stage.engine.mixer.cue_mix = 0.3;
        stage.frames();
        CHECK(stage.window.text("deck2Name") == "a track.wav");
        CHECK(stage.window.text("deck2State") == "playing");
        CHECK(stage.window.text("deck2Position") == "0:02.5");
        CHECK(stage.window.text("deck2Left") == "-0:07.5");
        CHECK(stage.window.text("deck2Length") == "0:10.0");
        CHECK(stage.window.text("deck2Rate") == "+4.0 %");
        CHECK(stage.window.text("deck2TrimText") == "-6.0 dB");
        CHECK(stage.lit("deck2Play"));
        CHECK(stage.lit("deck2Phones"));
        CHECK(stage.lit("deck2SideThru"));
        CHECK(!stage.lit("deck2SideB"));
        CHECK(stage.position("deck2TempoSlider") == Approx(0.75));
        CHECK(stage.position("deck2Fader") == Approx(0.25));
        CHECK(stage.position("deck2Trim") == Approx(0.25));
        CHECK(stage.position("crossfader") == Approx(0.75));
        CHECK(stage.position("mainLevel") == Approx(0.5));
        CHECK(stage.window.text("mainLevelText") == "-12.0 dB");
        CHECK(stage.position("headphoneLevel") == Approx(0.1));
        CHECK(stage.window.text("headphoneLevelText") == "-40.0 dB");
        CHECK(stage.position("cueMix") == Approx(0.3));
        // Its own controls, and nobody else's.
        CHECK(stage.window.text("deck1State") == "paused");
        CHECK(stage.position("deck1Fader") == 1.0);

        // Beyond the slider.
        deck.rate = 1.5;
        stage.frames();
        CHECK(stage.position("deck2TempoSlider") == 1.0);
        CHECK(stage.window.text("deck2Rate") == "+50.0 %");
        CHECK(stage.commands().empty());

        // The tempo needs a grid.
        CHECK(stage.window.text("deck2PanelTempo").empty());
        stage.analyze(1, {.low = 200, .mid = 100, .high = 50}, 120.0);
        deck.rate = 1.05;
        stage.frames();
        CHECK(stage.window.text("deck2PanelTempo") == "126.0");
        CHECK(stage.window.text("deck2Tempo") == "126.0");
    }

    SECTION("2 or 4 decks") {
        CHECK(stage.lit("showFour"));
        CHECK(!stage.lit("showTwo"));
        stage.click("showTwo");
        stage.frames();
        CHECK(stage.lit("showTwo"));
        CHECK(stage.property("waveforms", "decks").toInt() == 2);
        CHECK(stage.window.visible("deck2Panel"));
        CHECK(!stage.window.visible("deck3Panel"));
        CHECK(!stage.window.visible("deck4Panel"));
        CHECK(stage.window.visible("deck4Load"));
        // A hidden deck's keys do nothing.
        stage.type({.key = Qt::Key_X, .scan_code = 53});
        CHECK(stage.commands().empty());
        stage.engine.decks[2].playing = true;
        stage.frames();
        CHECK(stage.property("waveforms", "decks").toInt() == 4);
        CHECK(stage.window.visible("deck3Panel"));
        CHECK(!stage.window.enabled("showTwo"));
        stage.engine.decks[2].playing = false;
        stage.frames();
        CHECK(stage.window.enabled("showTwo"));
    }
}

TEST_CASE("Panels: the layout", "[ui][deck-views]") {
    const int shown = GENERATE(2, 4);
    const auto [width, height] =
        GENERATE(table<int, int>({{1152, 720}, {1280, 800}, {2560, 1440}}));
    const bool crowded = GENERATE(false, true);
    CAPTURE(shown, width, height, crowded);
    Stage stage{crowded ? static_cast<std::size_t>(shown) : 0};
    CHECK(stage.window.window().minimumWidth() == 1152);
    CHECK(stage.window.window().minimumHeight() == 720);
    CHECK(stage.window.window().width() == 1280);
    CHECK(stage.window.window().height() == 800);
    stage.window.window().resize(width, height);
    if (shown == 4 && !crowded) {
        stage.click("showFour");
    }
    if (crowded) {
        for (std::size_t deck = 0; std::cmp_less(deck, shown); ++deck) {
            stage.load(deck, std::string(200, 'W') + " - \xE6\x9B\xB2.flac");
            stage.analyze(deck, {.low = 200, .mid = 100, .high = 50});
            // The widest values.
            std::span{stage.engine.decks}[deck].rate = -4.0;
            std::span{stage.engine.channels}[deck].trim_db = -12.0;
        }
        stage.engine.mixer.main_level_db = -40.0;
        // The session's line, with something to say.
        stage.window.made_up().lose();
    }
    stage.frames();
    REQUIRE(stage.property("waveforms", "decks").toInt() == shown);
    CHECK(stage.window.text("sessionLine").empty() != crowded);

    const std::vector<std::string> names = items(shown, crowded);
    const QRectF window{0.0, 0.0, static_cast<double>(width), static_cast<double>(height)};
    std::vector<std::pair<std::string, QRectF>> places;
    for (const std::string& name : names) {
        CAPTURE(name);
        CHECK(stage.window.visible(name));
        const QRectF place = stage.place(name);
        if (!place.isEmpty()) {
            CHECK(window.contains(place));
        }
        for (const auto& [other, taken] : places) {
            CAPTURE(other);
            CHECK(!place.intersects(taken));
        }
        places.emplace_back(name, place);
    }

    // A control can be hit, and an overview read.
    for (std::size_t deck = 0; std::cmp_less(deck, shown); ++deck) {
        CAPTURE(deck);
        CHECK(stage.place(named(deck, "Overview")).height() >= 24.0);
        CHECK(stage.place(named(deck, "Overview")).width() >= 200.0);
        CHECK(stage.property(named(deck, "Fader"), "travel").toDouble() >= 60.0);
        for (const std::string_view what : {"Cue", "Play", "Slower", "Faster", "Phones", "SideA"}) {
            CAPTURE(what);
            CHECK(stage.place(named(deck, what)).width() >= 24.0);
            CHECK(stage.place(named(deck, what)).height() >= 20.0);
        }
    }

    // From top to bottom, and the decks around the strip.
    const QRectF rows = stage.place("waveforms");
    const QRectF library = stage.place("library");
    CHECK(rows.top() >= stage.place("showFour").bottom());
    CHECK(rows.width() == width);
    CHECK(library.height() >= 120.0);
    CHECK(library.bottom() <= height);
    CHECK(library.contains(stage.place("deck4Load")));
    for (int deck = 0; deck < shown; ++deck) {
        CAPTURE(deck);
        const QRectF panel = stage.place(named(static_cast<std::size_t>(deck), "Panel"));
        CHECK(panel.top() >= rows.bottom());
        CHECK(panel.bottom() <= library.top());
        const QRectF strip = stage.place("crossfader");
        CHECK((deck % 2 == 0 ? panel.right() <= strip.left() : panel.left() >= strip.right()));
        if (deck >= 2) {
            CHECK(panel.top() >=
                  stage.place(named(static_cast<std::size_t>(deck) - 2, "Panel")).bottom());
        }
    }
}

TEST_CASE("Panels: the overview", "[ui][deck-views]") {
    Stage stage{2};
    ks::client::DeckInfo& deck = stage.engine.decks[0];
    deck.position = 220'500.0;
    deck.cue = 88'200.0;
    stage.frames();
    const auto pictures = [&stage] { return stage.property("deck1Overview", "pictures").toInt(); };
    const auto line = [&stage](std::string_view name) {
        const QRectF overview = stage.place("deck1Overview");
        return (stage.place(name).center().x() - overview.left()) / overview.width();
    };
    /// In the overview's middle, `part` of the way along.
    const auto at = [&stage](double part) {
        const QRectF overview = stage.place("deck1Overview");
        return QPointF{overview.left() + (part * overview.width()), overview.center().y()};
    };

    SECTION("the lines, with a waveform or without") {
        for (const bool analyzed : {false, true}) {
            CAPTURE(analyzed);
            if (analyzed) {
                stage.analyze(0, {.low = 255, .mid = 0, .high = 0});
                stage.frames();
            }
            CHECK(stage.window.visible("deck1OverviewPosition"));
            CHECK(stage.window.visible("deck1OverviewCue"));
            CHECK(line("deck1OverviewPosition") == Approx(0.5).margin(0.005));
            CHECK(line("deck1OverviewCue") == Approx(0.2).margin(0.005));
            const QRectF overview = stage.place("deck1Overview");
            CHECK(stage.place("deck1OverviewPosition").height() == Approx(overview.height()));
        }
        deck.position = 330'750.0;
        deck.cue = 0.0;
        stage.frames();
        CHECK(line("deck1OverviewPosition") == Approx(0.75).margin(0.005));
        CHECK(line("deck1OverviewCue") == Approx(0.0).margin(0.005));
    }

    SECTION("nothing on an empty deck, or without a length") {
        const bool empty = GENERATE(true, false);
        CAPTURE(empty);
        if (empty) {
            deck = ks::client::DeckInfo{};
        } else {
            deck.complete = false;
            deck.track_frames = ks::ipc::kMaxTrackFrames;
        }
        stage.frames();
        CHECK(!stage.window.visible("deck1OverviewPosition"));
        CHECK(!stage.window.visible("deck1OverviewCue"));
    }

    SECTION("its colours, and the part that has been played") {
        for (const auto& [point, color] :
             {std::pair{ks::ipc::WaveformPoint{.low = 255, .mid = 0, .high = 0},
                        ks::ui_model::kLowBandColor},
              std::pair{ks::ipc::WaveformPoint{.low = 0, .mid = 255, .high = 0},
                        ks::ui_model::kMidBandColor},
              std::pair{ks::ipc::WaveformPoint{.low = 0, .mid = 0, .high = 255},
                        ks::ui_model::kHighBandColor}}) {
            const QColor expected{color.red, color.green, color.blue};
            CAPTURE(expected.name().toStdString());
            stage.analyze(0, point);
            const QImage image = stage.picture();
            for (const double part : {0.55, 0.7, 0.95}) {
                CAPTURE(part);
                const QColor pixel = image.pixelColor(at(part).toPoint());
                CHECK(pixel.name().toStdString() == expected.name().toStdString());
            }
            const int bright = light(image, at(0.7));
            for (const double part : {0.05, 0.35, 0.45}) {
                CAPTURE(part);
                CHECK(light(image, at(part)) < bright * 3 / 4);
                CHECK(light(image, at(part)) > bright / 10);
            }
        }
        // Silence is as dark as what's behind it.
        stage.analyze(0, {});
        const QImage silent = stage.picture();
        CHECK(light(silent, at(0.7)) < 150);
    }

    SECTION("the picture is made once for a track and a size") {
        stage.analyze(0, {.low = 200, .mid = 100, .high = 50});
        stage.frames(5);
        const int before = pictures();
        CHECK(before >= 1);
        deck.playing = true;
        for (int frame = 0; frame < 100; ++frame) {
            deck.position += 735.0;
            stage.frames(1);
        }
        CHECK(pictures() == before);
        CHECK(line("deck1OverviewPosition") == Approx(294'000.0 / 441'000.0).margin(0.005));

        const double width = stage.place("deck1Overview").width();
        stage.window.window().resize(1'600, 800);
        stage.frames(5);
        REQUIRE(stage.place("deck1Overview").width() > width);
        CHECK(pictures() > before);
        // Qt may lay the window out in more than one step, but not in many.
        CHECK(pictures() <= before + 4);
        const int resized = pictures();
        stage.frames(20);
        CHECK(pictures() == resized);
    }

    SECTION("the cue point in the row") {
        const QRectF rows = stage.place("waveforms");
        const int span = stage.property("waveforms", "span").toInt();
        deck.cue = 220'500.0 - 44'100.0;
        stage.frames();
        CHECK(stage.window.visible("deck1RowCue"));
        CHECK(stage.place("deck1RowCue").center().x() ==
              Approx((rows.width() / 2.0) - (rows.width() / span)).margin(1.0));
        CHECK(stage.place("deck1RowCue").top() >= rows.top());
        CHECK(stage.place("deck1RowCue").bottom() <= rows.center().y() + 1.0);
        deck.position = 440'000.0;
        stage.frames();
        CHECK(!stage.window.visible("deck1RowCue"));
    }
}

TEST_CASE("Panels: seeking", "[ui][deck-views]") {
    Stage stage;
    ks::client::DeckInfo& deck = stage.engine.decks[2];
    const auto along = [&stage](double part) {
        const QRectF overview = stage.place("deck3Overview");
        return QPointF{overview.left() + (part * overview.width()), overview.center().y()};
    };
    const auto marked = [&stage] {
        const QRectF overview = stage.place("deck3Overview");
        return (stage.place("deck3OverviewPosition").center().x() - overview.left()) /
               overview.width();
    };

    SECTION("in the overview, playing or paused") {
        deck.playing = GENERATE(false, true);
        CAPTURE(deck.playing);
        stage.frames();
        stage.mouse_down(along(0.3));
        stage.frames();
        CHECK(marked() == Approx(0.3).margin(0.01));
        stage.mouse_move(along(0.6));
        stage.frames();
        CHECK(marked() == Approx(0.6).margin(0.01));
        // Nothing until it's let go, and then once.
        CHECK(stage.commands().empty());
        stage.mouse_up(along(0.6));
        CHECK(value_of(stage.commands(), ks::ipc::CommandType::Seek, 2) ==
              Approx(0.6 * 441'000.0).margin(2'000.0));
        CHECK(marked() == Approx(0.6).margin(0.01));
    }

    SECTION("in the overview, beyond its end and what has been decoded") {
        stage.mouse_down(along(0.5));
        stage.mouse_move(along(3.0));
        stage.mouse_up(along(3.0));
        CHECK(stage.commands() == Commands{seek(2, 441'000.0)});
        deck.complete = false;
        deck.frames_ready = 100'000;
        deck.position = 0.0;
        stage.frames();
        stage.click("deck3Overview");
        CHECK(stage.commands() == Commands{seek(2, 100'000.0)});
    }

    /// In the middle of deck 3's row, `pixels` to the right of its middle.
    const auto in_row = [&stage](double pixels) {
        const QRectF rows = stage.place("waveforms");
        return QPointF{rows.center().x() + pixels, rows.top() + (rows.height() * 5.0 / 8.0)};
    };
    const double frames_per_pixel =
        stage.property("waveforms", "span").toInt() * 44'100.0 / stage.place("waveforms").width();

    SECTION("by dragging a paused deck's row") {
        deck.position = 200'000.0;
        stage.frames();
        stage.mouse_down(in_row(100.0));
        CHECK(stage.commands().empty());
        stage.mouse_move(in_row(130.0));
        CHECK(value_of(stage.commands(), ks::ipc::CommandType::Seek, 2) ==
              Approx(200'000.0 - (30.0 * frames_per_pixel)).margin(2.0));
        // Several moves between two frames are one seek, from where the drag
        // began, so that nothing adds up.
        for (int move = 1; move <= 50; ++move) {
            stage.mouse_move(in_row(130.0 - (2.0 * move)));
        }
        CHECK(value_of(stage.commands(), ks::ipc::CommandType::Seek, 2) ==
              Approx(200'000.0 + (70.0 * frames_per_pixel)).margin(2.0));
        stage.mouse_up(in_row(30.0));
        CHECK(stage.commands().empty());
        // The cue point goes where the hand has put it.
        stage.click("deck3Cue");
        CHECK(value_of(stage.commands(), ks::ipc::CommandType::SetCuePoint, 2) ==
              Approx(200'000.0 + (70.0 * frames_per_pixel)).margin(2.0));
    }

    SECTION("not by dragging a row that plays, or an empty one") {
        const bool empty = GENERATE(false, true);
        CAPTURE(empty);
        deck.position = 200'000.0;
        deck.playing = true;
        if (empty) {
            deck = ks::client::DeckInfo{};
        }
        stage.frames();
        stage.mouse_down(in_row(0.0));
        stage.mouse_move(in_row(50.0));
        stage.mouse_up(in_row(50.0));
        CHECK(stage.commands().empty());
    }

    SECTION("not once it plays") {
        deck.position = 200'000.0;
        stage.frames();
        stage.mouse_down(in_row(0.0));
        stage.type({.key = Qt::Key_X, .scan_code = 53});
        CHECK(stage.commands() == Commands{set_playing(2, true)});
        stage.mouse_move(in_row(50.0));
        stage.mouse_up(in_row(50.0));
        CHECK(stage.commands().empty());
    }

    SECTION("the wheel still zooms") {
        const int span = stage.property("waveforms", "span").toInt();
        stage.wheel("waveforms", 1);
        CHECK(stage.property("waveforms", "span").toInt() < span);
        CHECK(stage.commands().empty());
    }
}

TEST_CASE("Panels: who gets the keys", "[ui][deck-views]") {
    Stage stage;
    stage.activate(true);
    const Key cue{.key = Qt::Key_A, .scan_code = 38};
    const Key play{.key = Qt::Key_S, .scan_code = 39};
    const Key faster{.key = Qt::Key_W, .scan_code = 25};
    const Key space{.key = Qt::Key_Space, .scan_code = 65};
    /// Whether deck 1's PLAY is on its key.
    const auto window_has_keys = [&stage, play] {
        const bool playing = stage.engine.decks[0].playing;
        stage.type(play);
        return stage.commands() == Commands{set_playing(0, !playing)};
    };
    CHECK(window_has_keys());

    SECTION("a field, while it's written in") {
        stage.click("deck2Path");
        for (const Key& key : {cue, play, faster}) {
            stage.type(key);
        }
        CHECK(stage.commands().empty());
        // Enter gives them back.
        stage.type({.key = Qt::Key_Return, .scan_code = 36});
        CHECK(window_has_keys());
    }

    SECTION("a click on any control gives them back") {
        for (const std::string_view name :
             {"deck1Cue", "deck1Play", "deck1Slower", "deck1Phones", "deck1SideThru",
              "deck1TempoSlider", "deck1Fader", "deck1Trim", "deck1Overview", "crossfader",
              "mainLevel", "showFour", "waveforms", "deck3Load"}) {
            CAPTURE(name);
            stage.click("deck2Path");
            stage.click(name);
            static_cast<void>(stage.commands());
            CHECK(window_has_keys());
        }
    }

    SECTION("Space doesn't press what was clicked last") {
        for (const std::string_view name : {"deck1Play", "deck1Phones", "deck2SideThru"}) {
            CAPTURE(name);
            stage.click(name);
            CHECK(stage.commands().size() == 1);
            stage.type(space);
            CHECK(stage.commands().empty());
        }
    }

    SECTION("Tab reaches every control") {
        const Key tab{.key = Qt::Key_Tab, .scan_code = 23};
        std::vector<std::string> wanted;
        for (std::size_t deck = 0; deck < kStateDecks; ++deck) {
            for (const std::string_view what : kTransport) {
                wanted.push_back(named(deck, what));
            }
            for (const std::string_view what : kChannel) {
                wanted.push_back(named(deck, what));
            }
            wanted.push_back(named(deck, "Path"));
            wanted.push_back(named(deck, "Load"));
        }
        wanted.insert(wanted.end(), kStrip.begin(), kStrip.end());
        wanted.insert(wanted.end(), {"showTwo", "showFour"});
        for (int press = 0; press < 200 && !wanted.empty(); ++press) {
            stage.type(tab);
            // The item itself, or something in it, has the keys.
            for (const QQuickItem* has = stage.window.window().activeFocusItem(); has != nullptr;
                 has = has->parentItem()) {
                std::erase(wanted, has->objectName().toStdString());
            }
        }
        CAPTURE(wanted);
        CHECK(wanted.empty());
        CHECK(stage.commands().empty());
    }

    SECTION("not with Ctrl, Alt, or Meta") {
        for (const Qt::KeyboardModifier modifier :
             {Qt::ControlModifier, Qt::AltModifier, Qt::MetaModifier}) {
            CAPTURE(static_cast<int>(modifier));
            for (const Key& key : {cue, play, faster}) {
                stage.type(key, modifier);
            }
            CHECK(stage.commands().empty());
        }
    }

    SECTION("a window that stops being the active one lets everything go") {
        static_cast<void>(window_has_keys()); // Paused again.
        REQUIRE(!stage.engine.decks[0].playing);
        const bool by_key = GENERATE(true, false);
        CAPTURE(by_key);
        if (by_key) {
            stage.key_down(cue);
        } else {
            stage.mouse_down("deck1Cue");
        }
        CHECK(stage.commands() == Commands{set_playing(0, true)});
        stage.activate(false);
        CHECK(stage.commands() == Commands{set_playing(0, false), seek(0, 0.0)});
        // The release that comes later, or not at all, does nothing.
        stage.activate(true);
        if (by_key) {
            stage.key_up(cue);
        } else {
            stage.mouse_up("deck1Cue");
        }
        CHECK(stage.commands().empty());
        CHECK(window_has_keys());
    }

    SECTION("a nudge and a slider are let go too") {
        stage.key_down(faster);
        CHECK(stage.commands().size() == 1);
        const QPointF from = stage.place("crossfader").center();
        stage.mouse_down(from);
        stage.activate(false);
        CHECK(stage.commands() == Commands{set_rate(0, 1.0)});
        stage.mouse_move(from + stage.way("crossfader", 0.2));
        CHECK(stage.commands().empty());
    }

    SECTION("the question about closing lets everything go") {
        // Deck 1 plays, from the check above, so closing asks.
        stage.engine.decks[1].position = 0.0;
        stage.key_down({.key = Qt::Key_K, .scan_code = 45});
        CHECK(stage.commands() == Commands{set_playing(1, true)});
        stage.window.close();
        REQUIRE(stage.until([&stage] { return stage.window.visible("closeKeep"); }));
        CHECK(stage.commands() == Commands{set_playing(1, false), seek(1, 0.0)});
        // Its own keys aren't ours.
        stage.type(play);
        CHECK(stage.commands().empty());
        stage.type({.key = Qt::Key_Escape, .scan_code = 9});
        REQUIRE(stage.until([&stage] { return !stage.window.visible("closeKeep"); }));
        CHECK(window_has_keys());
        CHECK(stage.window.finished() == 0);
    }
}

TEST_CASE("Panels: disabled controls", "[ui][deck-views]") {
    const auto check_transport = [](const Stage& stage, std::size_t deck, bool enabled) {
        for (const std::string_view what : kTransport) {
            CAPTURE(deck, what);
            CHECK(stage.window.enabled(named(deck, what)) == enabled);
        }
        CAPTURE(deck);
        CHECK(stage.window.enabled(named(deck, "Overview")) == enabled);
    };
    const auto check_mixer = [](const Stage& stage, bool enabled) {
        for (std::size_t deck = 0; deck < kStateDecks; ++deck) {
            for (const std::string_view what : kChannel) {
                CAPTURE(deck, what);
                CHECK(stage.window.enabled(named(deck, what)) == enabled);
            }
        }
        for (const std::string_view name : kStrip) {
            CAPTURE(name);
            CHECK(stage.window.enabled(name) == enabled);
        }
    };

    SECTION("an empty deck, whose mixer channel still works") {
        Stage stage{1};
        check_transport(stage, 0, true);
        check_transport(stage, 1, false);
        check_mixer(stage, true);
        CHECK(stage.window.text("deck2Name") == "empty");
        // Its keys do nothing either, but for the headphones.
        for (const Key& key :
             {Key{.key = Qt::Key_K, .scan_code = 45}, Key{.key = Qt::Key_L, .scan_code = 46},
              Key{.key = Qt::Key_P, .scan_code = 33}}) {
            stage.type(key);
        }
        CHECK(stage.commands().empty());
        stage.type({.key = Qt::Key_J, .scan_code = 44});
        CHECK(stage.commands() == Commands{set_channel_cue(1, true)});
        drag(stage, "deck2Fader", -0.5);
        CHECK(stage.commands().size() == 1);
    }

    SECTION("no ring") {
        Stage stage{4, false};
        for (std::size_t deck = 0; deck < kStateDecks; ++deck) {
            check_transport(stage, deck, false);
        }
        check_mixer(stage, false);
        // It still shows the engine's state.
        stage.engine.channels[0].fader = 0.25;
        stage.frames();
        CHECK(stage.position("deck1Fader") == Approx(0.25));
        CHECK(stage.window.enabled("showTwo"));
    }

    SECTION("an engine that has gone, and is back") {
        Stage stage;
        stage.mouse_down("deck1Cue");
        CHECK(stage.commands() == Commands{set_playing(0, true)});
        // Its heartbeat stands still.
        REQUIRE(stage.window.until([&stage] { return !stage.window.enabled("deck1Play"); }));
        // Not all of them, perhaps, in the same instant.
        stage.window.pump(Milliseconds{200});
        for (std::size_t deck = 0; deck < kStateDecks; ++deck) {
            check_transport(stage, deck, false);
        }
        check_mixer(stage, false);
        stage.mouse_up("deck1Cue");

        // A new engine: another connection's ring.
        stage.engine.decks[0].playing = false;
        stage.engine.publish();
        stage.window.made_up().connect(stage.engine.controls());
        REQUIRE(stage.until([&stage] { return stage.window.enabled("deck1Play"); }));
        check_mixer(stage, true);
    }

    SECTION("a supervisor that has gone") {
        Stage stage;
        stage.window.made_up().lose();
        stage.frames();
        for (std::size_t deck = 0; deck < kStateDecks; ++deck) {
            check_transport(stage, deck, true);
            CAPTURE(deck);
            CHECK(!stage.window.enabled(named(deck, "Load")));
        }
        check_mixer(stage, true);
        CHECK(!stage.window.text("sessionLine").empty());
        stage.click("deck1Play");
        CHECK(stage.commands() == Commands{set_playing(0, true)});
        drag(stage, "crossfader", 0.25);
        CHECK(stage.commands().size() == 1);
    }

    SECTION("a full ring says so") {
        Stage stage;
        // Nothing reads it.
        for (std::size_t i = 0; i < ks::ipc::kCommandRingCapacity + 1; ++i) {
            stage.click("deck1Phones");
        }
        stage.frames();
        CHECK(!stage.window.text("sessionLine").empty());
        CHECK(stage.engine.read().size() == ks::ipc::kCommandRingCapacity);
    }
}
