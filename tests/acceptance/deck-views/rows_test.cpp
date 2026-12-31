// SPDX-License-Identifier: GPL-3.0-or-later
// Acceptance test for specs/deck-views/spec.md requirement 30: the renderer with
// 2 rows and with 4. It draws, on Linux to a private X server, so it can't run in
// a build loop's sandbox.

#include <ks/ui/waveform_renderer.h>
#include <ks/ui_model/colors.h>
#include <ks/ui_model/waveform.h>

#include "canvas_support.h"
#include "waveform_support.h"
#include "xvfb_support.h"
#include <catch2/catch_test_macros.hpp>

#include <QImage>
#include <QSize>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>

TEST_CASE("Renderer: two rows", "[ui][deck-views]") {
    using namespace ks::waveforms::test;
    using namespace ks::ui_model;
    using ks::ui::WaveformRow;

    constexpr int kWidth = 960;
    constexpr int kHeight = 400;
    constexpr std::uint64_t kFrames = 44'100ULL * 60;
    const PrivateDisplay display;
    const Application application;
    Canvas canvas{QSize{kWidth, kHeight}};
    ks::ui::WaveformRenderer renderer;

    // One band to a deck, so that each row shows whose it is; deck 4 is silent.
    const auto row = [](WaveformPoint point) {
        auto waveform = std::make_shared<const TrackWaveform>(
            make_waveform(make_analysis(kFrames, 44'100, 0.0, 0.0, point), 44'100));
        const auto deck = playing_deck(1'323'000.0, 1.0, 44'100, kFrames);
        return WaveformRow{.view = row_view(deck, deck.position, waveform.get(), 8, kWidth),
                           .waveform = waveform};
    };
    const ks::ui::WaveformRows rows{row({.low = 255, .mid = 0, .high = 0}),
                                    row({.low = 0, .mid = 255, .high = 0}),
                                    row({.low = 0, .mid = 0, .high = 255}), WaveformRow{}};

    const auto check = [&](std::size_t shown) {
        CAPTURE(shown);
        const std::uint64_t before = renderer.work().quads;
        const QImage image = canvas.picture(renderer, rows, shown);
        CHECK(renderer.work().quads == before + shown);
        const int height = kHeight / static_cast<int>(shown);
        constexpr std::array kColors{kLowBandColor, kMidBandColor, kHighBandColor, kRowColor};
        for (std::size_t index = 0; index < shown; ++index) {
            CAPTURE(index);
            const int top = static_cast<int>(index) * height;
            // Near its middle, and the playhead all the way down.
            for (const double part : {0.35, 0.65}) {
                CHECK(has_color(image, 100, top + static_cast<int>(part * height),
                                std::span{kColors}[index]));
            }
            for (const double part : {0.05, 0.5, 0.9}) {
                CHECK(has_color(image, kWidth / 2, top + static_cast<int>(part * height),
                                kPlayheadColor));
            }
            // The line under it.
            CHECK(has_color(image, 100, top + height - 1, kRowEdgeColor));
        }
    };
    check(4);
    check(2);
    // And back, with the same tracks.
    check(4);
    CHECK(renderer.work().uploads <= 6);
    // Neither fewer than 1 nor more than there are.
    check(1);
    static_cast<void>(canvas.picture(renderer, rows, 9));
}
