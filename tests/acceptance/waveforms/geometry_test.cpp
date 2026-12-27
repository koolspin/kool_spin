// SPDX-License-Identifier: GPL-3.0-or-later
// Acceptance tests for specs/waveforms/spec.md: a waveform's smaller copies,
// and where everything is in a row (requirements 10, 13, 14, 17, 18, and 20).

#include <ks/analysis/results.h>
#include <ks/client/snapshot.h>
#include <ks/ipc/analysis_segment.h>
#include <ks/ui_model/waveform.h>

#include "waveform_support.h"
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <vector>

namespace {

using namespace ks::ui_model;
using namespace ks::waveforms::test;
using ks::client::DeckInfo;

constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();
constexpr double kInf = std::numeric_limits<double>::infinity();
constexpr double kWidth = 1'920.0;

/// Points that vary, always the same way.
std::vector<WaveformPoint> varied(std::size_t count) {
    std::vector<WaveformPoint> points(count);
    std::uint32_t x = 1;
    for (WaveformPoint& point : points) {
        x = (x * 1'103'515'245U) + 12'345U;
        point = {.low = static_cast<std::uint8_t>(x >> 8U),
                 .mid = static_cast<std::uint8_t>(x >> 16U),
                 .high = static_cast<std::uint8_t>(x >> 24U)};
    }
    return points;
}

WaveformPoint higher(WaveformPoint a, WaveformPoint b) {
    return {.low = std::max(a.low, b.low),
            .mid = std::max(a.mid, b.mid),
            .high = std::max(a.high, b.high)};
}

} // namespace

TEST_CASE("Waveforms: smaller copies keep the peaks", "[model]") {
    for (const std::size_t count :
         {std::size_t{0}, std::size_t{1}, std::size_t{2}, std::size_t{3}, std::size_t{36'001},
          static_cast<std::size_t>(ks::ipc::kMaxWaveformPoints)}) {
        CAPTURE(count);
        ks::analysis::Analysis analysis;
        analysis.waveform.frames_per_point = 441;
        analysis.waveform.points = varied(count);
        analysis.frames = count * 441;
        const TrackWaveform waveform = make_waveform(analysis, 44'100);
        CHECK(waveform.sample_rate == 44'100);
        CHECK(waveform.frames == analysis.frames);
        CHECK(waveform.frames_per_point == 441);
        if (count == 0) {
            CHECK(waveform.levels.empty());
            continue;
        }

        REQUIRE_FALSE(waveform.levels.empty());
        const auto level = [&waveform](std::size_t index) {
            const Level& found = waveform.levels.at(index);
            REQUIRE(found.first + found.points <= waveform.points.size());
            return std::span{waveform.points}.subspan(found.first, found.points);
        };
        CHECK(std::ranges::equal(level(0), analysis.waveform.points));
        for (std::size_t n = 1; n < waveform.levels.size(); ++n) {
            CAPTURE(n);
            const std::span<const WaveformPoint> above = level(n - 1);
            const std::span<const WaveformPoint> points = level(n);
            REQUIRE(points.size() == (above.size() + 1) / 2);
            std::size_t wrong = 0;
            for (std::size_t i = 0; i < points.size(); ++i) {
                const WaveformPoint left = above[2 * i];
                const WaveformPoint right =
                    (2 * i) + 1 < above.size() ? above[(2 * i) + 1] : WaveformPoint{};
                wrong += points[i] == higher(left, right) ? 0 : 1;
            }
            CHECK(wrong == 0);
        }
        CHECK(waveform.levels.back().points == 1);
    }
}

TEST_CASE("Waveforms: rows and grid lines", "[model]") {
    SECTION("the spans") {
        Zoom zoom;
        CHECK(zoom.span() == 8);
        zoom.in();
        CHECK(zoom.span() == 4);
        zoom.in();
        zoom.in();
        zoom.in();
        CHECK(zoom.span() == 2);
        for (const int span : {4, 8, 16, 32, 64, 64}) {
            zoom.out();
            CHECK(zoom.span() == span);
        }
    }

    SECTION("time is the scale") {
        // Ten minutes at 126 BPM, whose first beat is at 0.25 s.
        const TrackWaveform waveform =
            make_waveform(make_analysis(26'460'000, 44'100, 126.0, 11'025.0), 44'100);
        for (const int span : kSpans) {
            for (const double rate : {1.0, 1.06, 0.5, -1.0}) {
                CAPTURE(span, rate);
                const double position_s = 100.0;
                const DeckInfo deck = playing_deck(position_s * 44'100.0, rate);
                const RowView view = row_view(deck, deck.position, &waveform, span, kWidth);
                // Of the track.
                const double pixels_per_s = kWidth / (span * std::abs(rate));
                const double left_s = position_s - (kWidth / 2.0 / pixels_per_s);

                CHECK_FALSE(view.empty);
                CHECK(view.start == Catch::Approx(960.0 - (position_s * pixels_per_s)));
                CHECK(view.end == Catch::Approx(960.0 + (500.0 * pixels_per_s)));

                // The finest copy with at most 2 points to a pixel.
                REQUIRE(view.level.has_value());
                const std::size_t level = view.level.value_or(0);
                const double scale = std::exp2(static_cast<double>(level));
                CHECK(view.points_per_pixel == Catch::Approx(100.0 / pixels_per_s / scale));
                CHECK(view.points_per_pixel <= 2.0);
                CHECK((level == 0 || view.points_per_pixel > 1.0));
                CHECK(view.first_point == Catch::Approx(left_s * 100.0 / scale));

                const double beat = 60.0 / 126.0 * pixels_per_s;
                if (beat >= kMinLineSpacing) {
                    CHECK(view.line_spacing == Catch::Approx(beat));
                    CHECK(view.first_line >= 0.0);
                    CHECK(view.first_line < beat);
                    const double line_s = left_s + (view.first_line / pixels_per_s);
                    const double beats = (line_s - 0.25) / (60.0 / 126.0);
                    CHECK(std::abs(beats - std::round(beats)) * beat < 0.1);
                } else {
                    CHECK(view.line_spacing == 0.0);
                }
            }
        }
        // Too close together: 64 s of a deck at four times its speed.
        const DeckInfo fast = playing_deck(4'410'000.0, 4.0);
        CHECK(row_view(fast, fast.position, &waveform, 64, kWidth).line_spacing == 0.0);
    }

    SECTION("only over the track") {
        const TrackWaveform waveform =
            make_waveform(make_analysis(441'000, 44'100, 120.0, 11'025.0), 44'100);
        const DeckInfo deck = playing_deck(0.0, 1.0, 44'100, 441'000);
        const RowView at_start = row_view(deck, 0.0, &waveform, 8, kWidth);
        CHECK(at_start.start == 960.0);
        CHECK(at_start.first_point == Catch::Approx(-400.0));
        // Beats at 0.25 s, 0.75 s, and so on, to the row's end at 4 s.
        const std::vector<double> first = grid_lines(at_start, kWidth);
        REQUIRE(first.size() == 8);
        CHECK(first.front() == Catch::Approx(960.0 + 60.0));
        // The last is at 9.75 s.
        const std::vector<double> last =
            grid_lines(row_view(deck, 441'000.0, &waveform, 8, kWidth), kWidth);
        REQUIRE(last.size() == 8);
        CHECK(last.back() == Catch::Approx(960.0 - 60.0));
    }

    SECTION("three hours in") {
        constexpr std::uint32_t kRate = 22'050;
        constexpr std::uint64_t kFrames = std::uint64_t{kRate} * 3 * 3'600;
        const double bpm = 127.43;
        const TrackWaveform waveform =
            make_waveform(make_analysis(kFrames, kRate, bpm, 1'234.5), kRate);
        const DeckInfo deck =
            playing_deck(static_cast<double>(kFrames) - 1'000.0, 1.0, kRate, kFrames);
        const double pixels_per_frame = kWidth / 2.0 / kRate;
        const RowView view = row_view(deck, deck.position, &waveform, 2, kWidth);
        const std::vector<double> lines = grid_lines(view, kWidth);
        REQUIRE_FALSE(lines.empty());
        const double beat = 60.0 / bpm * kRate;
        for (const double line : lines) {
            const double frame = deck.position + ((line - 960.0) / pixels_per_frame);
            const double n = std::round((frame - 1'234.5) / beat);
            CHECK(std::abs(frame - (1'234.5 + (n * beat))) * pixels_per_frame < 0.1);
        }
        CHECK(view.first_point ==
              Catch::Approx((deck.position - kRate) / waveform.frames_per_point).epsilon(1e-9));
    }

    SECTION("without a waveform") {
        DeckInfo deck = playing_deck(0.0);
        const RowView whole = row_view(deck, 0.0, nullptr, 8, kWidth);
        CHECK_FALSE(whole.empty);
        CHECK(whole.start == 960.0);
        CHECK(whole.end == Catch::Approx(960.0 + (600.0 * 240.0)));
        CHECK_FALSE(whole.level.has_value());
        CHECK(whole.line_spacing == 0.0);
        // Still being decoded: the estimate, or none.
        deck.complete = false;
        deck.track_frames = 441'000;
        deck.frames_ready = 44'100;
        CHECK(row_view(deck, 0.0, nullptr, 8, kWidth).end == Catch::Approx(960.0 + 2'400.0));
        deck.track_frames = ks::ipc::kMaxTrackFrames;
        CHECK(row_view(deck, 0.0, nullptr, 8, kWidth).end == kInf);
    }

    SECTION("nothing, slow, and beyond belief") {
        const TrackWaveform waveform =
            make_waveform(make_analysis(26'460'000, 44'100, 126.0), 44'100);
        const DeckInfo deck = playing_deck(0.0);
        CHECK(row_view(deck, std::nullopt, &waveform, 8, kWidth) == RowView{});
        CHECK(row_view(deck, 0.0, &waveform, 8, 0.0) == RowView{});
        CHECK(row_view(playing_deck(0.0, kNaN), 0.0, &waveform, 8, kWidth) == RowView{});
        CHECK(row_view(deck, kNaN, &waveform, 8, kWidth) == RowView{});
        for (const double slow : {0.0, 0.05, -0.05}) {
            CAPTURE(slow);
            CHECK(row_view(playing_deck(0.0, slow), 0.0, &waveform, 8, kWidth) ==
                  row_view(playing_deck(0.0, kMinDrawnRate), 0.0, &waveform, 8, kWidth));
        }
        for (const double far : {1e300, -1e300}) {
            const RowView view = row_view(deck, far, &waveform, 8, kWidth);
            CHECK(std::isfinite(view.first_point));
            CHECK(std::isfinite(view.first_line));
            CHECK(grid_lines(view, kWidth).empty());
        }
    }

    SECTION("the tempo") {
        const auto text = [](double bpm, double rate) {
            const TrackWaveform waveform =
                make_waveform(make_analysis(4'410'000, 44'100, bpm), 44'100);
            return tempo_text(&waveform, rate);
        };
        CHECK(text(126.0, 1.0) == "126.0");
        CHECK(text(126.0, 1.02) == "128.5");
        // Folded into 65 to 140, and then sped up.
        CHECK(text(63.0, 1.0) == "126.0");
        CHECK(text(174.0, 1.0) == "87.0");
        CHECK(text(138.0, 1.05) == "144.9");
        CHECK(text(126.0, -1.0) == "126.0");
        CHECK(text(0.0, 1.0).empty());
        CHECK(text(126.0, kNaN).empty());
        CHECK(text(126.0, 1e300).empty());
        CHECK(tempo_text(nullptr, 1.0).empty());
        // The lines are the folded grid's.
        const TrackWaveform fast = make_waveform(make_analysis(4'410'000, 44'100, 174.0), 44'100);
        REQUIRE(fast.grid.has_value());
        CHECK(fast.grid.value_or(ks::analysis::Grid{}).bpm == 87.0);
    }

    SECTION("the right track") {
        const TrackWaveform waveform = make_waveform(make_analysis(441'000, 44'100), 44'100);
        DeckInfo deck = playing_deck(0.0, 1.0, 44'100, 441'000);
        CHECK(fits(waveform, deck));
        deck.frames_ready = 440'999;
        CHECK_FALSE(fits(waveform, deck));
        // Still being decoded, so its length isn't known.
        deck.complete = false;
        CHECK(fits(waveform, deck));
        deck.track_sample_rate = 48'000;
        CHECK_FALSE(fits(waveform, deck));
    }
}
