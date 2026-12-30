// SPDX-License-Identifier: GPL-3.0-or-later
// Acceptance tests for specs/waveforms/spec.md: the renderer, drawn into an
// image (requirements 12 and 15 to 21).

#include <ks/analysis/results.h>
#include <ks/client/snapshot.h>
#include <ks/ui/waveform_renderer.h>
#include <ks/ui_model/colors.h>
#include <ks/ui_model/waveform.h>

#include "canvas_support.h"
#include "hardware.h"
#include "waveform_support.h"
#include "xvfb_support.h"
#include <catch2/catch_test_macros.hpp>

#include <QColor>
#include <QImage>
#include <QSize>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

namespace {

using namespace ks::ui_model;
using namespace ks::waveforms::test;
using ks::client::DeckInfo;
using ks::ui::WaveformRenderer;
using ks::ui::WaveformRow;
using ks::ui::WaveformRows;

constexpr int kWidth = 960;
constexpr int kHeight = 400;
constexpr int kRowHeight = kHeight / 4;
constexpr double kFramesPerPoint = 441.0;

using Shared = std::shared_ptr<const TrackWaveform>;

Shared share(const ks::analysis::Analysis& analysis, std::uint32_t sample_rate = 44'100) {
    return std::make_shared<const TrackWaveform>(make_waveform(analysis, sample_rate));
}

/// A row that shows `waveform` with track frame `position` at the playhead.
WaveformRow row(const Shared& waveform, double position, int span = 8, double width = kWidth) {
    const DeckInfo deck = playing_deck(position, 1.0, waveform->sample_rate, waveform->frames);
    return {.view = row_view(deck, position, waveform.get(), span, width), .waveform = waveform};
}

/// The colours a row can have at `distance`, in half rows, from its middle, for
/// a point with every band at `value`. Drawn over each other, the last wins.
Color band_at(double distance, std::uint8_t value) {
    const double height = std::sqrt(value / 255.0);
    if (distance < 0.55 * height) {
        return kHighBandColor;
    }
    if (distance < 0.80 * height) {
        return kMidBandColor;
    }
    return distance < height ? kLowBandColor : kRowColor;
}

} // namespace

TEST_CASE("Renderer: bands and lines", "[ui]") {
    const PrivateDisplay display;
    const Application application;
    Canvas canvas{QSize{kWidth, kHeight}};
    WaveformRenderer renderer;

    constexpr std::uint64_t kFrames = 44'100ULL * 60;
    const auto flat = [](WaveformPoint point, double bpm = 0.0) {
        return share(make_analysis(kFrames, 44'100, bpm, 0.0, point));
    };
    // 120 pixels a second, so a beat at 120 BPM is 60 pixels.
    const Shared loud = flat({.low = 255, .mid = 255, .high = 255});
    const Shared half = flat({.low = 128, .mid = 128, .high = 128});
    const Shared bass = flat({.low = 200, .mid = 0, .high = 0}, 120.0);
    WaveformRows rows{row(loud, 1'323'000.0), row(half, 1'323'000.0),
                      row(bass, 1'323'000.0 + 183.75), WaveformRow{}};
    const QImage image = canvas.picture(renderer, rows);
    if (const auto save = Environment::get("KS_SAVE_PICTURES")) {
        image.save(QString::fromStdString(*save + "/bands.png"));
    }

    SECTION("the bands, by height") {
        for (const auto& [index, value] : {std::pair{0, 255}, std::pair{1, 128}}) {
            CAPTURE(index);
            const int middle = (index * kRowHeight) + (kRowHeight / 2);
            // In the middle of each band, above and below.
            for (const double distance : {0.1, 0.3, 0.45, 0.5, 0.65, 0.9}) {
                CAPTURE(distance);
                const double edge = std::sqrt(value / 255.0);
                const double nearest =
                    std::min({std::abs(distance - (0.55 * edge)),
                              std::abs(distance - (0.80 * edge)), std::abs(distance - edge)});
                if (nearest * kRowHeight / 2.0 < 3.0) {
                    continue; // Too near an edge to tell.
                }
                const Color expected = band_at(distance, static_cast<std::uint8_t>(value));
                const int offset = static_cast<int>(distance * kRowHeight / 2.0);
                CHECK(has_color(image, 100, middle - offset, expected));
                CHECK(has_color(image, 100, middle + offset, expected));
            }
        }
        // Low alone: 200 is 89% of the way.
        CHECK(has_color(image, 100, 250, kLowBandColor));
        CHECK(has_color(image, 100, 250 - 40, kLowBandColor));
        CHECK(has_color(image, 100, 250 - 48, kRowColor));
    }

    SECTION("the grid, the playhead, and an empty row") {
        // The third row's position puts a line in the middle of a pixel: half
        // a pixel is 183.75 frames.
        const std::vector<double> lines = grid_lines(rows[2].view, kWidth);
        REQUIRE(lines.size() == 16);
        const int above = 250 - 48;
        for (const double line : lines) {
            const int x = static_cast<int>(line);
            // Clear of the playhead, and of the image's edges.
            if (std::abs(x - (kWidth / 2)) > 3 && x >= 3 && x + 3 < kWidth) {
                CHECK(has_color(image, x, above, kGridLineColor));
                CHECK(has_color(image, x + 3, above, kRowColor));
                CHECK(has_color(image, x - 3, above, kRowColor));
            }
        }
        for (int index = 0; index < 4; ++index) {
            CAPTURE(index);
            for (const int y : {5, 50, 90}) {
                CHECK(has_color(image, kWidth / 2, (index * kRowHeight) + y, kPlayheadColor));
            }
        }
        for (const int x : {10, 300, 470, 490, 950}) {
            CHECK(has_color(image, x, 350, kRowColor));
        }
    }

    SECTION("the track's ends") {
        // Its start is 2 s after the left edge, and there's nothing before it.
        rows[0] = row(loud, 88'200.0);
        rows[1] = row(loud, static_cast<double>(kFrames) - 88'200.0);
        // Without a waveform, only the lines.
        DeckInfo deck = playing_deck(88'200.0, 1.0, 44'100, kFrames);
        rows[2] = {.view = row_view(deck, deck.position, nullptr, 8, kWidth), .waveform = nullptr};
        const QImage ends = canvas.picture(renderer, rows);
        CHECK(has_color(ends, 230, 50, kRowColor));
        CHECK(has_color(ends, 250, 50, kHighBandColor));
        CHECK(has_color(ends, 710, 150, kHighBandColor));
        CHECK(has_color(ends, 730, 150, kRowColor));
        CHECK(has_color(ends, 240, 250, kTrackEdgeColor));
        CHECK(has_color(ends, 230, 250, kRowColor));
        CHECK(has_color(ends, 250, 250, kRowColor));
    }
}

TEST_CASE("Renderer: a lone peak is always visible", "[ui]") {
    const PrivateDisplay display;
    const Application application;
    constexpr int kWide = 1'920;
    constexpr int kLow = 80;
    Canvas canvas{QSize{kWide, kLow}};
    WaveformRenderer renderer;

    // One loud point, 100 s into 200.
    constexpr std::size_t kPeak = 10'000;
    ks::analysis::Analysis analysis = make_analysis(44'100ULL * 200, 44'100);
    analysis.waveform.points.at(kPeak) = {.low = 255, .mid = 0, .high = 0};
    const Shared waveform = share(analysis);
    for (const int span : kSpans) {
        const double pixels_per_point = kWide / (span * 100.0);
        // It moves across a pixel, or a point, whichever is more.
        for (int step = 0; step < 16; ++step) {
            CAPTURE(span, step);
            const double moved = (step / 16.0) * std::max(1.0, 1.0 / pixels_per_point);
            // To the left of the playhead, by a quarter of the row.
            const double position = ((static_cast<double>(kPeak) + 0.5 + moved) * kFramesPerPoint) +
                                    (span / 4.0 * 44'100.0);
            const QImage image =
                canvas.picture(renderer, {row(waveform, position, span, kWide), {}, {}, {}});
            const double x = (kWide / 4.0) - (moved * pixels_per_point);
            const int reach = static_cast<int>(std::ceil(2.0 * pixels_per_point)) + 2;
            int found = 0;
            for (int at = static_cast<int>(x) - reach; at <= static_cast<int>(x) + reach; ++at) {
                // Halfway from the row's middle to its edge.
                found += difference(image.pixelColor(at, 5), kLowBandColor) <= 2 ? 1 : 0;
            }
            CHECK(found >= 1);
        }
    }
}

TEST_CASE("Renderer: work per frame", "[ui]") {
    const PrivateDisplay display;
    const Application application;
    Canvas canvas{QSize{kWidth, kHeight}};

    const auto bytes = [&canvas](double minutes) {
        CAPTURE(minutes);
        const auto frames = static_cast<std::uint64_t>(minutes * 60.0 * 22'050.0);
        const Shared one = share(make_analysis(frames, 22'050, 126.0), 22'050);
        const Shared two = share(make_analysis(frames, 22'050, 124.0), 22'050);
        WaveformRenderer renderer;
        const auto rows_at = [&](int frame) {
            const double position = 22'050.0 * (10.0 + (frame / 60.0));
            // Two decks with the same track share it.
            return WaveformRows{row(one, position), row(one, position + 5.0), row(two, position),
                                WaveformRow{}};
        };
        canvas.draw(renderer, rows_at(0));
        const ks::ui::WaveformWork first = renderer.work();
        CHECK(first.uploads == 2);
        CHECK(first.quads == 4);
        for (int frame = 1; frame <= 100; ++frame) {
            canvas.draw(renderer, rows_at(frame));
        }
        const ks::ui::WaveformWork after = renderer.work();
        CHECK(after.frames == 101);
        CHECK(after.uploads == 2);
        CHECK(after.quads == 404);
        CHECK(after.uniform_bytes > first.uniform_bytes);

        // One that leaves its row is forgotten, and uploaded if it returns.
        canvas.draw(renderer, {row(one, 0.0), {}, {}, {}});
        CHECK(renderer.work().uploads == 2);
        canvas.draw(renderer, rows_at(0));
        CHECK(renderer.work().uploads == 3);
        renderer.release();
        return after.uniform_bytes - first.uniform_bytes;
    };
    CHECK(bytes(1.0) == bytes(180.0));
}

TEST_CASE("Renderer: a lost device", "[ui]") {
    const PrivateDisplay display;
    const Application application;
    const ks::analysis::Analysis analysis =
        make_analysis(44'100ULL * 60, 44'100, 126.0, 0.0, {.low = 200, .mid = 120, .high = 40});
    const Shared waveform = share(analysis);
    const WaveformRows rows{row(waveform, 441'000.0), row(waveform, 882'000.0, 32), {}, {}};

    WaveformRenderer renderer;
    auto canvas = std::make_unique<Canvas>(QSize{kWidth, kHeight});
    const QImage before = canvas->picture(renderer, rows);
    // Not an empty picture.
    CHECK(has_color(before, 100, 50, kHighBandColor));
    renderer.release();
    canvas.reset();
    canvas = std::make_unique<Canvas>(QSize{kWidth, kHeight});
    CHECK(canvas->picture(renderer, rows) == before);
    CHECK(renderer.work().uploads == 2);
    renderer.release();
}

TEST_CASE("Renderer: time per frame", "[ui][hardware]") {
    ks::test::hardware_test_only();
    // The machine's own graphics driver. The platform opens no window.
    Environment environment;
    environment.set("QT_QPA_PLATFORM", "offscreen");
    const Application application;
    constexpr int kWide = 3'840;
    Canvas canvas{QSize{kWide, 800}};
    CAPTURE(canvas.device());
    CHECK_FALSE(canvas.device().contains("llvmpipe"));

    WaveformRows rows;
    std::vector<Shared> waveforms;
    waveforms.reserve(rows.size());
    for (std::size_t n = 0; n < rows.size(); ++n) {
        waveforms.push_back(share(make_analysis(44'100ULL * 360, 44'100, 126.0 + double(n), 0.0,
                                                {.low = 200, .mid = 120, .high = 40})));
    }
    WaveformRenderer renderer;
    std::vector<double> times_ms;
    for (int frame = 0; frame < 1'060; ++frame) {
        for (std::size_t n = 0; n < rows.size(); ++n) {
            rows.at(n) = row(waveforms.at(n), 44'100.0 * (60.0 + (frame / 60.0)), 8, kWide);
        }
        const auto start = std::chrono::steady_clock::now();
        canvas.draw(renderer, rows);
        const std::chrono::duration<double, std::milli> took =
            std::chrono::steady_clock::now() - start;
        // The first compile the shaders, and upload the waveforms.
        if (frame >= 60) {
            times_ms.push_back(took.count());
        }
    }
    renderer.release();
    std::ranges::sort(times_ms);
    const double p99 = times_ms.at(times_ms.size() * 99 / 100);
    ks::test::report_measurement("waveforms at 3840 x 800 p50", times_ms.at(times_ms.size() / 2),
                                 "ms", 4.0);
    ks::test::report_measurement("waveforms at 3840 x 800 p99", p99, "ms", 4.0);
    CHECK(p99 < 4.0);
}
