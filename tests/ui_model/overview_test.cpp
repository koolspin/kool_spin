// SPDX-License-Identifier: GPL-3.0-or-later
// What the acceptance tests leave out of the overview's arithmetic
// (specs/deck-views/spec.md requirements 6, 7, and 9 to 11).

#include <ks/ui_model/overview.h>

#include <ks/analysis/results.h>
#include <ks/client/snapshot.h>
#include <ks/ipc/analysis_segment.h>
#include <ks/ui_model/decks.h>
#include <ks/ui_model/waveform.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>

namespace {

using Catch::Approx;
using ks::client::DeckInfo;
using ks::ipc::WaveformPoint;
using ks::ui_model::cue_x;
using ks::ui_model::deck_text;
using ks::ui_model::dragged_frame;
using ks::ui_model::make_waveform;
using ks::ui_model::overview_columns;
using ks::ui_model::overview_frame;
using ks::ui_model::time_left_text;
using ks::ui_model::TrackFiles;
using ks::ui_model::TrackWaveform;

constexpr std::uint64_t kPoint = 441;

DeckInfo ten_seconds() {
    DeckInfo deck;
    deck.loaded = true;
    deck.complete = true;
    deck.track_id = 1;
    deck.track_sample_rate = 44'100;
    deck.track_frames = 441'000;
    deck.frames_ready = 441'000;
    deck.rate = 1.0;
    return deck;
}

/// A waveform of `frames` frames whose points are all different from their
/// neighbours'.
TrackWaveform uneven(std::uint64_t frames) {
    ks::analysis::Analysis analysis;
    analysis.frames = frames;
    analysis.waveform.frames_per_point = static_cast<std::uint32_t>(kPoint);
    const std::uint64_t points = (frames + kPoint - 1) / kPoint;
    for (std::uint64_t n = 0; n < points; ++n) {
        analysis.waveform.points.push_back({.low = static_cast<std::uint8_t>(n * 37 % 251),
                                            .mid = static_cast<std::uint8_t>(n * 101 % 241),
                                            .high = static_cast<std::uint8_t>(n * 59 % 239)});
    }
    return make_waveform(analysis, 44'100);
}

/// The highest low band of the points that touch columns `first` to before
/// `end` of `width`.
int highest_low(const TrackWaveform& waveform, std::uint64_t first, std::uint64_t end,
                std::uint64_t width) {
    int highest = 0;
    for (std::uint64_t n = 0; n < waveform.levels.front().points; ++n) {
        const std::uint64_t from = n * kPoint;
        const std::uint64_t to = std::min<std::uint64_t>(from + kPoint, waveform.frames);
        if (to * width > first * waveform.frames && from * width < end * waveform.frames) {
            highest = std::max(highest, int{waveform.points[static_cast<std::size_t>(n)].low});
        }
    }
    return highest;
}

} // namespace

TEST_CASE("Overview: columns of an uneven track", "[ui-model]") {
    // The last point is short, so the columns go by the track's frames.
    const std::uint64_t frames = GENERATE(1U, 441U, 442U, 44'000U, 300'001U);
    const TrackWaveform waveform = uneven(frames);
    for (const int width : {1, 2, 3, 99, 100, 101, 340, 1'000}) {
        CAPTURE(frames, width);
        const auto columns = static_cast<std::uint64_t>(width);
        const std::vector<WaveformPoint> found = overview_columns(waveform, width);
        REQUIRE(found.size() == columns);
        for (std::uint64_t x = 0; x < columns; ++x) {
            CAPTURE(x);
            const int low = found[static_cast<std::size_t>(x)].low;
            CHECK(low >= highest_low(waveform, x, x + 1, columns));
            CHECK(low <= highest_low(waveform, x == 0 ? 0 : x - 1, x + 2, columns));
        }
    }
}

TEST_CASE("Overview: an estimate that was too short", "[ui-model]") {
    DeckInfo deck = ten_seconds();
    deck.complete = false;
    deck.track_frames = 400'000;
    // More has been decoded than the overview shows.
    CHECK(overview_frame(deck, 500.0, 500.0) == 400'000.0);
}

TEST_CASE("Overview: a deck without a usable state", "[ui-model]") {
    DeckInfo deck = ten_seconds();
    SECTION("no sample rate") {
        deck.track_sample_rate = 0;
        CHECK(!dragged_frame(deck, 0.0, 5.0, 8, 1'280.0));
        CHECK(!cue_x(deck, 0.0, 8, 1'280.0));
        CHECK(time_left_text(deck) == "-:--.-");
    }
    SECTION("a rate that no deck has") {
        deck.rate = std::numeric_limits<double>::quiet_NaN();
        CHECK(!dragged_frame(deck, 0.0, 5.0, 8, 1'280.0));
        CHECK(!cue_x(deck, 0.0, 8, 1'280.0));
    }
    SECTION("a cue point that's infinite") {
        deck.cue = std::numeric_limits<double>::infinity();
        CHECK(!cue_x(deck, 0.0, 8, 1'280.0));
    }
    SECTION("before the track") {
        deck.position = -44'100.0;
        CHECK(deck_text(deck, TrackFiles{}).position == "-:--.-");
        CHECK(time_left_text(deck) == "-:--.-");
    }
    SECTION("empty, with the last track's numbers") {
        deck.loaded = false;
        CHECK(!overview_frame(deck, 5.0, 500.0));
        CHECK(!dragged_frame(deck, 0.0, 5.0, 8, 1'280.0));
        CHECK(!cue_x(deck, 0.0, 8, 1'280.0));
        CHECK(time_left_text(deck).empty());
    }
}

TEST_CASE("Overview: the cue point at the row's edges", "[ui-model]") {
    DeckInfo deck = ten_seconds();
    deck.cue = 44'100.0;
    // 2 s across 1,000 pixels, so an edge is 1 s from the playhead.
    CHECK(cue_x(deck, 88'200.0, 2, 1'000.0).value_or(-1.0) == Approx(0.0).margin(1e-9));
    CHECK(cue_x(deck, 0.0, 2, 1'000.0).value_or(-1.0) == Approx(1'000.0));
    CHECK(!cue_x(deck, 88'300.0, 2, 1'000.0));
}

TEST_CASE("Overview: the time left of an estimate", "[ui-model]") {
    DeckInfo deck = ten_seconds();
    deck.complete = false;
    deck.frames_ready = 44'100;
    deck.position = 22'050.0;
    CHECK(time_left_text(deck) == "-0:09.5");
}
