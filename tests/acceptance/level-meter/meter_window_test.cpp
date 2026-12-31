// SPDX-License-Identifier: GPL-3.0-or-later
// Acceptance tests for specs/level-meter/spec.md: the meter in the window's
// header, with a session that the test makes up (requirements 11 to 16). What
// the items are called is in ../deck-views/stage_support.h.

#include <ks/ipc/state.h>
#include <ks/ui_model/colors.h>
#include <ks/ui_model/meter.h>

#include "stage_support.h"
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <QColor>
#include <QImage>
#include <QPointF>
#include <QRectF>
#include <array>
#include <cmath>
#include <string_view>

namespace {

using namespace ks::deck_views::test;
using Catch::Approx;
using ks::ui_model::Color;
using ks::ui_model::kMeterCeilingColor;
using ks::ui_model::kMeterColor;
using ks::ui_model::kMeterEmptyColor;
using ks::ui_model::kMeterLoudColor;
using ks::ui_model::kMeterOverColor;

constexpr std::string_view kLeft = "mainMeterLeft";
constexpr std::string_view kRight = "mainMeterRight";

double gain_of(double decibels) {
    return std::pow(10.0, decibels / 20.0);
}

/// Where `decibels` is on the bar called `bar`, halfway up it.
QPointF place_of(const Stage& stage, std::string_view bar, double decibels) {
    const QRectF place = stage.place(bar);
    return {place.left() + (place.width() * (decibels + 36.0) / 42.0), place.center().y()};
}

/// The colour of the bar called `bar` in the middle of the dB that starts at
/// `decibels`.
Color color_at(const Stage& stage, const QImage& image, std::string_view bar, int decibels) {
    const QColor color = image.pixelColor(place_of(stage, bar, decibels + 0.5).toPoint());
    return {.red = static_cast<std::uint8_t>(color.red()),
            .green = static_cast<std::uint8_t>(color.green()),
            .blue = static_cast<std::uint8_t>(color.blue())};
}

/// The colour of the dB that starts at `decibels`, on a bar that stands at `level`.
Color expected_color(int decibels, int level) {
    if (decibels >= level) {
        return kMeterEmptyColor;
    }
    if (decibels >= -1) {
        return kMeterOverColor;
    }
    return decibels >= -6 ? kMeterLoudColor : kMeterColor;
}

/// Checks the colour of every dB of `bar`, but those at the ceiling's line, when
/// it stands at `level`, a whole number of dB.
void check_bar(const Stage& stage, const QImage& image, std::string_view bar, int level) {
    CAPTURE(bar, level);
    for (int decibels = -36; decibels < 6; ++decibels) {
        CAPTURE(decibels);
        CHECK(color_at(stage, image, bar, decibels) == expected_color(decibels, level));
    }
}

CATCH_REGISTER_LISTENER(ApplicationListener)

} // namespace

TEST_CASE("Meter: the window", "[ui][meter]") {
    SECTION("its colours, and the ceiling's line") {
        Stage stage;
        check_bar(stage, stage.picture(), kLeft, -36);
        // Each bar has its own level.
        for (const auto& [left, right] :
             {std::array{-20, -9}, std::array{-3, -36}, std::array{3, -1}, std::array{12, 6}}) {
            CAPTURE(left, right);
            stage.engine.meters.main_left = gain_of(left);
            stage.engine.meters.main_right = gain_of(right);
            const QImage image = stage.picture();
            check_bar(stage, image, kLeft, left);
            check_bar(stage, image, kRight, right);
            for (const std::string_view bar : {kLeft, kRight}) {
                CAPTURE(bar);
                const QColor line = image.pixelColor(place_of(stage, bar, -1.0).toPoint());
                CHECK(line == QColor{kMeterCeilingColor.red, kMeterCeilingColor.green,
                                     kMeterCeilingColor.blue});
            }
        }
        // 8 pixels for each dB, and left above right.
        CHECK(stage.place(kLeft).width() == 336.0);
        CHECK(stage.place(kRight).width() == 336.0);
        CHECK(stage.place(kLeft).bottom() <= stage.place(kRight).top());
    }

    SECTION("LIMIT") {
        Stage stage;
        CHECK(!stage.lit("mainLimit"));
        const QPointF corner = stage.place("mainLimit").topLeft() + QPointF{4.0, 4.0};
        const QColor unlit = stage.picture().pixelColor(corner.toPoint());
        stage.engine.meters.main_limited_frames += 1;
        stage.frames();
        CHECK(stage.lit("mainLimit"));
        CHECK(stage.picture().pixelColor(corner.toPoint()) != unlit);
        // It goes out by itself.
        CHECK(stage.until([&stage] { return !stage.lit("mainLimit"); }));
    }

    SECTION("an engine that has gone, and is back") {
        Stage stage;
        stage.engine.meters = {.main_left = 1.0, .main_right = 1.0, .main_limited_frames = 7};
        stage.frames();
        CHECK(stage.property("mainMeter", "left_level").toDouble() == Approx(36.0 / 42.0));
        // Its heartbeat stands still.
        REQUIRE(stage.window.until(
            [&stage] { return stage.property("mainMeter", "left_level").toDouble() == 0.0; }));
        CHECK(stage.property("mainMeter", "right_level").toDouble() == 0.0);
        CHECK(!stage.lit("mainLimit"));

        stage.engine.publish();
        stage.window.made_up().connect(stage.engine.controls());
        CHECK(stage.until(
            [&stage] { return stage.property("mainMeter", "left_level").toDouble() > 0.8; }));
        CHECK(!stage.lit("mainLimit"));
    }

    SECTION("without a ring, and without a supervisor") {
        Stage stage{4, false};
        stage.window.made_up().lose();
        stage.engine.meters = {.main_left = 1.0, .main_right = 0.5, .main_limited_frames = 1};
        stage.frames();
        CHECK(stage.property("mainMeter", "left_level").toDouble() == Approx(36.0 / 42.0));
        CHECK(stage.property("mainMeter", "right_level").toDouble() ==
              Approx(ks::ui_model::meter_part(0.5)));
        CHECK(stage.lit("mainLimit"));
    }

    SECTION("its place") {
        const int shown = GENERATE(2, 4);
        const auto [width, height] =
            GENERATE(table<int, int>({{1152, 720}, {1280, 800}, {2560, 1440}}));
        CAPTURE(shown, width, height);
        Stage stage{static_cast<std::size_t>(shown)};
        stage.window.window().resize(width, height);
        stage.frames();
        const QRectF meter = stage.place("mainMeter");
        CHECK(stage.window.visible("mainMeter"));
        CHECK(std::abs(meter.center().x() - (width / 2.0)) <= 1.0);
        CHECK(meter.top() >= 0.0);
        CHECK(meter.bottom() <= stage.place("waveforms").top());
        for (const std::string_view inside :
             {"mainMeterText", "mainMeterLeft", "mainMeterRight", "mainLimit"}) {
            CAPTURE(inside);
            CHECK(stage.window.visible(inside));
            CHECK(meter.contains(stage.place(inside)));
        }
        for (const std::string_view other : {"outputText", "showTwo", "showFour"}) {
            CAPTURE(other);
            CHECK(!meter.intersects(stage.place(other)));
        }
        CHECK(!stage.place("mainMeterText").intersects(stage.place(kLeft)));
        CHECK(!stage.place("mainLimit").intersects(stage.place(kLeft)));
        CHECK(stage.window.text("mainMeterText") == "MAIN");
        // The output's text still fits.
        CHECK(!stage.property("outputText", "truncated").toBool());
    }
}
