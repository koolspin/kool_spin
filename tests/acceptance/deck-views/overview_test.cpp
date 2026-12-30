// SPDX-License-Identifier: GPL-3.0-or-later
// Acceptance test for specs/deck-views/spec.md requirements 6, 7, and 9 to 11:
// the overview's columns, and where a track's frames are in it and in a row.

#include <ks/ui_model/overview.h>

#include <ks/analysis/results.h>
#include <ks/client/snapshot.h>
#include <ks/ipc/analysis_segment.h>
#include <ks/ipc/track_segment.h>
#include <ks/ui_model/waveform.h>

#include "model_support.h"
#include "waveform_support.h"
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <utility>
#include <vector>

namespace {

using namespace ks::deck_views::test;
using namespace ks::ui_model;
using Catch::Approx;
using ks::client::DeckInfo;
using ks::ipc::WaveformPoint;
using ks::waveforms::test::make_analysis;

constexpr double kInf = std::numeric_limits<double>::infinity();
constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

/// The widths to try: every one up to 200, and then some up to 4,000.
std::vector<int> widths() {
    std::vector<int> all;
    for (int width = 1; width <= 4'000; width += width < 200 ? 1 : 61) {
        all.push_back(width);
    }
    all.push_back(4'000);
    return all;
}

/// Checks the columns of a track of `points` points with one peak, at `peak`.
/// REQUIREs only at the first thing that's wrong: there are millions.
void check_peak(std::size_t points, std::size_t peak) {
    CAPTURE(points, peak);
    constexpr std::uint32_t kPoint = 441;
    ks::analysis::Analysis analysis = make_analysis(std::uint64_t{points} * kPoint, 44'100);
    REQUIRE(analysis.waveform.points.size() == points);
    analysis.waveform.points.at(peak) = {.low = 200, .mid = 100, .high = 50};
    const TrackWaveform waveform = make_waveform(analysis, 44'100);
    for (const int width : widths()) {
        const std::vector<WaveformPoint> columns = overview_columns(waveform, width);
        CAPTURE(width);
        REQUIRE(columns.size() == static_cast<std::size_t>(width));
        const double scale = static_cast<double>(width) / static_cast<double>(points);
        const double left = static_cast<double>(peak) * scale;
        const double right = static_cast<double>(peak + 1) * scale;
        for (std::size_t x = 0; x < columns.size(); ++x) {
            const auto from = static_cast<double>(x);
            const WaveformPoint column = columns[x];
            // Clear of rounding: more than a thousandth of a pixel inside.
            if (from + 1.0 > left + 0.001 && from < right - 0.001 &&
                column != WaveformPoint{.low = 200, .mid = 100, .high = 50}) {
                CAPTURE(x);
                FAIL("the peak is missing from its column");
            }
            // A neighbouring column may have it too.
            if ((from + 2.0 < left - 0.001 || from - 1.0 > right + 0.001) &&
                column != WaveformPoint{}) {
                CAPTURE(x);
                FAIL("the peak is in a column that's not its own");
            }
        }
    }
}

} // namespace

TEST_CASE("Overview: columns and positions", "[deck-views]") {
    SECTION("a lone peak is in its column") {
        check_peak(1, 0);
        for (const std::size_t peak : {0U, 1U, 499U, 998U, 999U}) {
            check_peak(1'000, peak);
        }
        // 3 hours.
        const std::size_t peak = GENERATE(0U, 777'777U, 1'079'999U);
        check_peak(1'080'000, peak);
    }

    SECTION("nothing to show") {
        const TrackWaveform none = make_waveform(make_analysis(0, 44'100), 44'100);
        CHECK(overview_columns(none, 100).empty());
        CHECK(overview_columns(TrackWaveform{}, 100).empty());
        const TrackWaveform some = make_waveform(make_analysis(44'100, 44'100), 44'100);
        CHECK(overview_columns(some, 0).empty());
        CHECK(overview_columns(some, -5).empty());
    }

    SECTION("a frame to a place, and back") {
        const DeckInfo deck = loaded_deck();
        CHECK(overview_x(deck, 0.0, 500.0) == 0.0);
        CHECK(overview_x(deck, 220'500.0, 500.0) == 250.0);
        CHECK(overview_x(deck, 441'000.0, 500.0) == 500.0);
        CHECK(overview_x(deck, 500'000.0, 500.0) == 500.0);
        CHECK(overview_x(deck, -10.0, 500.0) == 0.0);
        CHECK(overview_frame(deck, 250.0, 500.0) == 220'500.0);
        CHECK(overview_frame(deck, -20.0, 500.0) == 0.0);
        CHECK(overview_frame(deck, 900.0, 500.0) == 441'000.0);
        for (const double x : {0.0, 1.0, 123.5, 499.0}) {
            const std::optional<double> frame = overview_frame(deck, x, 500.0);
            REQUIRE(frame);
            CHECK(overview_x(deck, frame.value_or(-1.0), 500.0).value_or(-1.0) ==
                  Approx(x).margin(1e-6));
        }
    }

    SECTION("no further than what has been decoded") {
        DeckInfo deck = loaded_deck();
        deck.complete = false;
        deck.frames_ready = 100'000;
        CHECK(overview_x(deck, 220'500.0, 500.0) == 250.0);
        CHECK(overview_frame(deck, 50.0, 500.0) == 44'100.0);
        CHECK(overview_frame(deck, 250.0, 500.0) == 100'000.0);
    }

    SECTION("the length that counts is what was decoded once that has ended") {
        DeckInfo deck = loaded_deck();
        deck.track_frames = 500'000;
        CHECK(overview_x(deck, 220'500.0, 500.0) == 250.0);
    }

    SECTION("places that aren't there") {
        DeckInfo unknown = loaded_deck();
        unknown.complete = false;
        unknown.track_frames = ks::ipc::kMaxTrackFrames;
        DeckInfo nothing = loaded_deck();
        nothing.track_frames = 0;
        nothing.frames_ready = 0;
        for (const DeckInfo& deck : {DeckInfo{}, unknown, nothing}) {
            CHECK(!overview_x(deck, 0.0, 500.0));
            CHECK(!overview_frame(deck, 10.0, 500.0));
        }
        const DeckInfo deck = loaded_deck();
        for (const double bad : {kNaN, kInf, -kInf}) {
            CHECK(!overview_x(deck, bad, 500.0));
            CHECK(!overview_frame(deck, bad, 500.0));
        }
        for (const double width : {0.0, -1.0, kNaN}) {
            CHECK(!overview_x(deck, 0.0, width));
            CHECK(!overview_frame(deck, 0.0, width));
        }
    }

    SECTION("dragging a row moves the track with the hand") {
        DeckInfo deck = loaded_deck();
        deck.rate = GENERATE(1.0, 1.06, 0.0, -1.0);
        const int span = GENERATE(2, 8, 64);
        CAPTURE(deck.rate, span);
        constexpr double kWidth = 1'280.0;
        const double from = 200'000.0;
        for (const double pixels : {-3.0, 0.0, 1.0, 40.0}) {
            CAPTURE(pixels);
            const std::optional<double> to = dragged_frame(deck, from, pixels, span, kWidth);
            REQUIRE(to);
            // What was at the playhead is where the hand has taken it.
            const RowView before = row_view(deck, from, nullptr, span, kWidth);
            const RowView after = row_view(deck, to, nullptr, span, kWidth);
            CHECK(after.start == Approx(before.start + pixels).margin(1e-6));
        }
        CHECK(dragged_frame(deck, from, 1e9, span, kWidth) == 0.0);
        CHECK(dragged_frame(deck, from, -1e9, span, kWidth) == 441'000.0);
        deck.complete = false;
        deck.frames_ready = 210'000;
        CHECK(dragged_frame(deck, from, -1e9, span, kWidth) == 210'000.0);
    }

    SECTION("rows that can't be dragged") {
        DeckInfo playing = loaded_deck();
        playing.playing = true;
        CHECK(!dragged_frame(playing, 1'000.0, 5.0, 8, 1'280.0));
        CHECK(!dragged_frame(DeckInfo{}, 1'000.0, 5.0, 8, 1'280.0));
        const DeckInfo deck = loaded_deck();
        CHECK(!dragged_frame(deck, kNaN, 5.0, 8, 1'280.0));
        CHECK(!dragged_frame(deck, 1'000.0, kNaN, 8, 1'280.0));
        CHECK(!dragged_frame(deck, 1'000.0, 5.0, 8, 0.0));
        CHECK(!dragged_frame(deck, 1'000.0, 5.0, 0, 1'280.0));
    }

    SECTION("the cue point in a row") {
        DeckInfo deck = loaded_deck();
        deck.cue = 100'000.0;
        CHECK(cue_x(deck, 100'000.0, 8, 1'280.0).value_or(-1.0) == Approx(640.0));
        // 8 s across 1,280 pixels: a second is 160.
        CHECK(cue_x(deck, 144'100.0, 8, 1'280.0).value_or(-1.0) == Approx(480.0));
        CHECK(cue_x(deck, 55'900.0, 8, 1'280.0).value_or(-1.0) == Approx(800.0));
        CHECK(!cue_x(deck, 300'000.0, 8, 1'280.0));
        CHECK(cue_x(deck, 300'000.0, 16, 1'280.0).has_value());
        deck.rate = 2.0;
        CHECK(cue_x(deck, 144'100.0, 8, 1'280.0).value_or(-1.0) == Approx(560.0));
        CHECK(!cue_x(deck, std::nullopt, 8, 1'280.0));
        CHECK(!cue_x(DeckInfo{}, 0.0, 8, 1'280.0));
        deck.cue = kNaN;
        CHECK(!cue_x(deck, 100'000.0, 8, 1'280.0));
    }

    SECTION("the time left") {
        const auto left = [](double position, std::uint64_t frames) {
            DeckInfo deck = loaded_deck();
            deck.track_frames = frames;
            deck.frames_ready = frames;
            deck.position = position;
            return time_left_text(deck);
        };
        constexpr std::uint64_t kSecond = 44'100;
        CHECK(left(0.0, 192 * kSecond) == "-3:12.0");
        CHECK(left(12.0 * kSecond, 192 * kSecond) == "-3:00.0");
        CHECK(left(192.0 * kSecond, 192 * kSecond) == "-0:00.0");
        // Past the end: shown as at it.
        CHECK(left(200.0 * kSecond, 192 * kSecond) == "-0:00.0");
        // 0:00.0 played and 0:09.9 long, as shown: 0:09.9 left.
        CHECK(left(0.09 * kSecond, (9 * kSecond) + 41'895) == "-0:09.9");
        // 0:00.1 played: 0:09.8.
        CHECK(left(0.11 * kSecond, (9 * kSecond) + 41'895) == "-0:09.8");
        CHECK(time_left_text(DeckInfo{}).empty());
        DeckInfo unknown = loaded_deck();
        unknown.complete = false;
        unknown.track_frames = ks::ipc::kMaxTrackFrames;
        CHECK(time_left_text(unknown) == "-:--.-");
        CHECK(left(kNaN, 192 * kSecond) == "-:--.-");
    }
}
