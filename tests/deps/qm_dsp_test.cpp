// SPDX-License-Identifier: GPL-3.0-or-later
// Smoke test for the vendored qm-dsp (ADR 0004 §8): its beat tracker finds the
// tempo of a click track. The BPM evaluation (step 7) measures it properly.

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <dsp/onsets/DetectionFunction.h>
#include <dsp/tempotracking/TempoTrackV2.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <span>
#include <vector>

namespace {

using Catch::Matchers::WithinRel;

constexpr int kRate = 44'100;
// About 11.6 ms between detection-function values, and a 1024-sample
// window, a power of two that resolves 43 Hz.
constexpr int kStep = 512;
constexpr int kWindow = 1'024;

/// `seconds` of mono clicks at `bpm`: each a 30 ms burst of decaying noise
/// over a decaying 60 Hz thump, the first at `first_beat` seconds.
std::vector<double> click_track(double bpm, double first_beat, double seconds) {
    const auto length = static_cast<std::size_t>(seconds * kRate);
    std::vector<double> samples(length, 0.0);
    const auto click = static_cast<std::size_t>(0.03 * kRate);
    std::uint32_t noise = 1;
    for (int beat = 0; first_beat + (static_cast<double>(beat) * 60.0 / bpm) < seconds; ++beat) {
        const auto start = static_cast<std::size_t>(
            (first_beat + (static_cast<double>(beat) * 60.0 / bpm)) * kRate);
        for (std::size_t n = 0; n < click && start + n < length; ++n) {
            noise = (noise * 1'664'525U) + 1'013'904'223U;
            const double white =
                (static_cast<double>(noise >> 8U) / static_cast<double>(1U << 24U)) - 0.5;
            const double t = static_cast<double>(n) / kRate;
            const double decay = std::exp(-t / 0.008);
            std::span{samples}[start + n] =
                decay * ((0.6 * white) + (0.4 * std::sin(2.0 * std::numbers::pi * 60.0 * t)));
        }
    }
    return samples;
}

/// The beats qm-dsp finds, in seconds.
std::vector<double> beats(const std::vector<double>& samples) {
    DFConfig config{};
    config.stepSize = kStep;
    config.frameLength = kWindow;
    config.DFType = DF_COMPLEXSD;
    config.dbRise = 3.0;
    config.adaptiveWhitening = false;
    config.whiteningRelaxCoeff = -1.0;
    config.whiteningFloor = -1.0;
    DetectionFunction detector{config};

    std::vector<double> df;
    std::vector<double> frame(kWindow, 0.0);
    for (std::size_t start = 0; start + kWindow <= samples.size(); start += kStep) {
        std::copy_n(samples.begin() + static_cast<std::ptrdiff_t>(start), kWindow, frame.begin());
        df.push_back(detector.processTimeDomain(frame.data()));
    }

    TempoTrackV2 tracker{static_cast<float>(kRate), kStep};
    std::vector<double> beat_period(df.size(), 0.0);
    std::vector<double> tempi;
    tracker.calculateBeatPeriod(df, beat_period, tempi);
    std::vector<double> found;
    tracker.calculateBeats(df, beat_period, found);
    for (double& beat : found) {
        beat = beat * kStep / kRate;
    }
    return found;
}

/// The tempo of a constant grid fitted to `beats` by least squares, in BPM.
double fitted_bpm(const std::vector<double>& beats) {
    const auto n = static_cast<double>(beats.size());
    double sum_i = 0.0;
    double sum_t = 0.0;
    double sum_ii = 0.0;
    double sum_it = 0.0;
    double i = 0.0;
    for (const double t : beats) {
        sum_i += i;
        sum_t += t;
        sum_ii += i * i;
        sum_it += i * t;
        i += 1.0;
    }
    const double seconds_per_beat =
        ((n * sum_it) - (sum_i * sum_t)) / ((n * sum_ii) - (sum_i * sum_i));
    return 60.0 / seconds_per_beat;
}

} // namespace

TEST_CASE("qm-dsp: the beat tracker finds a click track's tempo", "[deps][qm-dsp]") {
    const double bpm = GENERATE(100.0, 120.0, 128.0, 140.0);
    CAPTURE(bpm);
    constexpr double kSeconds = 30.0;
    const std::vector<double> found = beats(click_track(bpm, 0.25, kSeconds));

    // Nearly every click is a beat, ...
    const double expected = kSeconds * bpm / 60.0;
    CHECK(static_cast<double>(found.size()) >= expected - 4.0);
    CHECK(static_cast<double>(found.size()) <= expected + 1.0);
    // ... and a grid fitted to them has the track's tempo.
    REQUIRE(found.size() >= 2);
    CHECK_THAT(fitted_bpm(found), WithinRel(bpm, 0.005));
}
