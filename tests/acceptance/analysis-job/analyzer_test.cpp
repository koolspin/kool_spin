// SPDX-License-Identifier: GPL-3.0-or-later
// Acceptance tests for specs/analysis-job/spec.md: the analyzers
// (requirements 2 to 11), in the test's process, on signals the tests make
// and on data/drums.flac.

#include <ks/analysis/analyzer.h>

#include <ks/analysis/grid.h>
#include <ks/analysis/results.h>
#include <ks/analysis/versions.h>
#include <ks/ipc/analysis_segment.h>

#include "analysis_support.h"
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <numeric>
#include <optional>
#include <span>
#include <vector>

namespace {

namespace test = ks::analysis_job::test;
using Catch::Matchers::WithinAbs;
using ks::analysis::Analysis;
using ks::analysis::BpmRange;
using ks::analysis::Grid;
using ks::analysis::kDefaultBpmRange;
using ks::ipc::WaveformPoint;
using test::Signal;

/// The distance, in frames, from `frame` to the nearest point of the lattice
/// `anchor + k × spacing`, for any whole k.
double lattice_distance(double frame, double anchor, double spacing) {
    const double offset = std::fmod(frame - anchor, spacing);
    const double positive = offset < 0.0 ? offset + spacing : offset;
    return std::min(positive, spacing - positive);
}

/// The ratio, 0.5, 1, or 2, of `found` to `bpm` that `found` is within
/// `tolerance` of, or nothing.
std::optional<double> octave_of(double found, double bpm, double tolerance) {
    for (const double ratio : {1.0, 0.5, 2.0}) {
        if (std::abs(found - (bpm * ratio)) <= tolerance) {
            return ratio;
        }
    }
    return std::nullopt;
}

/// True if two analyses are the same, bit for bit: their doubles' bits too,
/// which operator== would let differ for 0 and -0.
bool same_bits(const Analysis& a, const Analysis& b) {
    const auto bits = [](double x) { return std::bit_cast<std::uint64_t>(x); };
    const auto optional_bits = [&](const std::optional<double>& x) {
        return x ? std::optional<std::uint64_t>{bits(*x)} : std::nullopt;
    };
    if (a.grid.has_value() != b.grid.has_value()) {
        return false;
    }
    if (a.grid && (bits(a.grid->bpm) != bits(b.grid->bpm) ||
                   bits(a.grid->first_beat) != bits(b.grid->first_beat))) {
        return false;
    }
    return a.beats == b.beats && a.frames == b.frames && a.waveform == b.waveform &&
           optional_bits(a.loudness.integrated) == optional_bits(b.loudness.integrated) &&
           bits(a.loudness.range) == bits(b.loudness.range) &&
           optional_bits(a.loudness.true_peak) == optional_bits(b.loudness.true_peak);
}

/// The points of `found` from `start` on.
std::span<const WaveformPoint> points_from(const Analysis& found, std::size_t start) {
    const std::span<const WaveformPoint> points{found.waveform.points};
    return points.subspan(std::min(start, points.size()));
}

/// The number of beats in `beats` within `tolerance` frames of a click in
/// `clicks`, which is sorted.
std::size_t beats_near(std::span<const std::uint64_t> beats, std::span<const std::uint64_t> clicks,
                       double tolerance) {
    return static_cast<std::size_t>(std::ranges::count_if(beats, [&](std::uint64_t beat) {
        const auto after = std::ranges::lower_bound(clicks, beat);
        const auto distance = [&](std::uint64_t click) {
            return std::abs(static_cast<double>(click) - static_cast<double>(beat));
        };
        return (after != clicks.end() && distance(*after) <= tolerance) ||
               (after != clicks.begin() && distance(*(after - 1)) <= tolerance);
    }));
}

} // namespace

TEST_CASE("Analysis: click tracks", "[analysis-job][analyzer]") {
    const std::uint32_t rate = GENERATE(44'100U, 48'000U);
    const double bpm = GENERATE(90.0, 120.0, 126.0, 140.0, 174.0);
    CAPTURE(rate, bpm);
    constexpr double kFirst = 0.25;
    constexpr double kSeconds = 60.0;
    const Analysis found = test::analyze(test::click_track(bpm, kFirst, kSeconds, rate));

    REQUIRE(found.grid.has_value());
    if (!found.grid) {
        return;
    }
    CAPTURE(found.grid->bpm, found.grid->first_beat, found.beats.size());
    // As found, or an octave away (step 7 scores which).
    const std::optional<double> ratio = octave_of(found.grid->bpm, bpm, 0.05);
    REQUIRE(ratio.has_value());
    if (!ratio) {
        return;
    }

    // The grid's beats, and the detected beats, lie on the clicks: on every
    // other one at half the tempo, and on the clicks and halfway between them
    // at twice it.
    const double period = 60.0 * rate / bpm;
    const double spacing = *ratio < 1.0 ? period : period / *ratio;
    const double anchor = kFirst * rate;
    const double ms = rate / 1'000.0;
    CHECK(found.grid->first_beat >= 0.0);
    CHECK(lattice_distance(found.grid->first_beat, anchor, spacing) <= 10.0 * ms);

    const auto near =
        static_cast<std::size_t>(std::ranges::count_if(found.beats, [&](std::uint64_t beat) {
            return lattice_distance(static_cast<double>(beat), anchor, spacing) <= 20.0 * ms;
        }));
    CHECK(!found.beats.empty());
    CHECK(static_cast<double>(near) >= 0.95 * static_cast<double>(found.beats.size()));
}

TEST_CASE("Analysis: the result doesn't depend on block sizes", "[analysis-job][analyzer]") {
    const Signal clicks = test::click_track(120.0, 0.25, 30.0, 44'100);
    const Signal drums = test::decoded(test::fixture("drums.flac"));
    for (const Signal* signal : {&clicks, &drums}) {
        const Analysis whole = test::analyze(*signal);
        CAPTURE(signal->frames(), whole.beats.size());
        CHECK(whole.frames == signal->frames());
        CHECK(whole.grid.has_value());
        for (const std::size_t block : {std::size_t{1}, std::size_t{37}, std::size_t{4'096}}) {
            CAPTURE(block);
            CHECK(same_bits(test::analyze(*signal, block), whole));
        }
        for (const std::uint32_t seed : {1U, 2U, 3U}) {
            CAPTURE(seed);
            CHECK(same_bits(test::analyze_randomly(*signal, seed), whole));
        }
    }
}

TEST_CASE("Analysis: loudness", "[analysis-job][analyzer]") {
    SECTION("EBU Tech 3341 test 1: integrated loudness") {
        // A stereo 1 kHz sine at -23 dBFS for 20 s measures -23.0 LUFS.
        const Analysis found =
            test::analyze(test::sine(1'000.0, test::amplitude_of(-23.0), 20.0, 48'000));
        REQUIRE(found.loudness.integrated.has_value());
        CHECK_THAT(found.loudness.integrated.value_or(0.0), WithinAbs(-23.0, 0.1));
    }

    SECTION("EBU Tech 3342 test 1: loudness range") {
        // 20 s of a 1 kHz sine at -20 LUFS, then 20 s at -30 LUFS: a range of
        // 10 LU. A stereo sine at x dBFS measures x LUFS (test 1 above).
        Signal signal = test::sine(1'000.0, test::amplitude_of(-20.0), 20.0, 48'000);
        const Signal quieter = test::sine(1'000.0, test::amplitude_of(-30.0), 20.0, 48'000);
        signal.samples.insert(signal.samples.end(), quieter.samples.begin(), quieter.samples.end());
        const Analysis found = test::analyze(signal);
        CHECK_THAT(found.loudness.range, WithinAbs(10.0, 1.0));
    }

    SECTION("true peak") {
        const Analysis found =
            test::analyze(test::sine(997.0, test::amplitude_of(-6.0), 10.0, 44'100));
        REQUIRE(found.loudness.true_peak.has_value());
        CHECK_THAT(found.loudness.true_peak.value_or(0.0), WithinAbs(-6.0, 0.2));
    }

    SECTION("silence") {
        const Analysis found = test::analyze(test::silence(441'000));
        CHECK_FALSE(found.loudness.integrated.has_value());
        CHECK_FALSE(found.loudness.true_peak.has_value());
        CHECK(found.loudness.range == 0.0);
    }
}

TEST_CASE("Analysis: the waveform", "[analysis-job][analyzer]") {
    // Points after the first 0.1 s, once the filters have settled.
    constexpr std::size_t kSettled = 10;

    SECTION("each band holds its own frequencies") {
        struct Case {
            double frequency;
            int band; // 0 low, 1 mid, 2 high
        };
        const Case one = GENERATE(Case{60.0, 0}, Case{1'000.0, 1}, Case{10'000.0, 2});
        CAPTURE(one.frequency);
        const Analysis found = test::analyze(test::sine(one.frequency, 0.5, 2.0, 44'100));
        const std::span<const WaveformPoint> settled = points_from(found, kSettled);
        REQUIRE(settled.size() == 190);
        for (const WaveformPoint& point : settled) {
            const std::array<int, 3> bands{point.low, point.mid, point.high};
            CAPTURE(bands);
            int band = 0;
            for (const int value : bands) {
                if (band == one.band) {
                    CHECK(std::abs(value - 128) <= 8);
                } else {
                    CHECK(value <= 16);
                }
                ++band;
            }
        }
    }

    SECTION("how many points") {
        const Analysis at_44 = test::analyze(test::silence(441'000, 44'100));
        CHECK(at_44.waveform.frames_per_point == 441);
        CHECK(at_44.waveform.points.size() == 1'000);
        const Analysis at_48 = test::analyze(test::silence(480'000, 48'000));
        CHECK(at_48.waveform.frames_per_point == 480);
        CHECK(at_48.waveform.points.size() == 1'000);
        const Analysis one_more = test::analyze(test::silence(441'001, 44'100));
        CHECK(one_more.waveform.points.size() == 1'001);
    }

    SECTION("a band above full scale saturates") {
        // A full-scale 60 Hz square wave: its fundamental alone is 4/pi of
        // full scale, so the low band peaks above 1, and must read 255, not a
        // value that wrapped around.
        Signal square{.rate = 44'100, .samples = {}};
        for (std::size_t n = 0; n < 88'200; ++n) {
            const float value = (n * 120 / 44'100) % 2 == 0 ? 1.0F : -1.0F;
            square.samples.push_back(value);
            square.samples.push_back(value);
        }
        const Analysis found = test::analyze(square);
        const std::span<const WaveformPoint> settled = points_from(found, kSettled);
        REQUIRE(settled.size() == 190);
        CHECK(std::ranges::all_of(settled,
                                  [](const WaveformPoint& point) { return point.low == 255; }));
    }
}

TEST_CASE("Analysis: silence and short tracks", "[analysis-job][analyzer]") {
    SECTION("nothing to analyze") {
        for (const std::uint64_t frames :
             {std::uint64_t{0}, std::uint64_t{1}, std::uint64_t{441'000}}) {
            CAPTURE(frames);
            const Analysis found = test::analyze(test::silence(frames));
            CHECK(found.frames == frames);
            CHECK(found.beats.empty());
            CHECK_FALSE(found.grid.has_value());
            CHECK_FALSE(found.loudness.integrated.has_value());
            CHECK_FALSE(found.loudness.true_peak.has_value());
            CHECK(found.waveform.frames_per_point == 441);
            CHECK(found.waveform.points.size() == ks::ipc::waveform_points(frames, 441));
            CHECK(std::ranges::all_of(found.waveform.points, [](const WaveformPoint& point) {
                return point == WaveformPoint{};
            }));
        }
    }

    SECTION("three clicks") {
        const Signal clicks = test::click_track(120.0, 1.0, 10.0, 44'100, 3);
        const Analysis found = test::analyze(clicks);
        const std::vector<std::uint64_t> frames = {test::click_frame(120.0, 1.0, 44'100, 0),
                                                   test::click_frame(120.0, 1.0, 44'100, 1),
                                                   test::click_frame(120.0, 1.0, 44'100, 2)};
        CAPTURE(found.beats);
        CHECK(found.beats.size() <= 3);
        CHECK(beats_near(found.beats, frames, 0.02 * 44'100) == found.beats.size());
        CHECK_FALSE(found.grid.has_value());
    }

    SECTION("silence around the music") {
        // 5 s of silence, 20 s of clicks, and 5 s of silence.
        constexpr double kFirst = 5.0;
        const int count = 40;
        const Signal clicks = test::click_track(120.0, kFirst, 30.0, 44'100, count);
        const Analysis found = test::analyze(clicks);
        REQUIRE(!found.beats.empty());
        const auto first = static_cast<double>(test::click_frame(120.0, kFirst, 44'100, 0));
        const auto last = static_cast<double>(test::click_frame(120.0, kFirst, 44'100, count - 1));
        CAPTURE(found.beats.front(), found.beats.back(), first, last);
        CHECK(static_cast<double>(found.beats.front()) >= first - (0.05 * 44'100));
        CHECK(static_cast<double>(found.beats.back()) <= last + (0.05 * 44'100));
        CHECK(found.grid.has_value());
    }
}

TEST_CASE("Analysis: bad samples count as silence", "[analysis-job][analyzer]") {
    const Signal clicks = test::click_track(126.0, 0.25, 30.0, 44'100);
    Signal zeroed = clicks;
    Signal bad = clicks;
    const std::span<float> zeroed_samples{zeroed.samples};
    const std::span<float> bad_samples{bad.samples};
    constexpr std::array<float, 3> kBad{std::numeric_limits<float>::quiet_NaN(),
                                        std::numeric_limits<float>::infinity(),
                                        -std::numeric_limits<float>::infinity()};
    // 1% of the samples, spread through the track, clicks included.
    std::size_t which = 0;
    for (std::size_t i = 0; i < bad_samples.size(); i += 97) {
        zeroed_samples[i] = 0.0F;
        bad_samples[i] = std::span{kBad}[which % kBad.size()];
        ++which;
    }
    const Analysis expected = test::analyze(zeroed);
    const Analysis found = test::analyze(bad);
    CHECK(expected.grid.has_value());
    CHECK(same_bits(found, expected));
}

TEST_CASE("Analysis: folding a grid", "[analysis-job][analyzer]") {
    REQUIRE(kDefaultBpmRange.valid());
    CHECK(kDefaultBpmRange == BpmRange{.low = 65.0, .high = 140.0});
    struct Case {
        double bpm;
        double folded;
    };
    const Case one =
        GENERATE(Case{65.0, 65.0}, Case{70.0, 70.0}, Case{130.0, 130.0}, Case{140.0, 140.0},
                 Case{64.9, 129.8}, Case{29.0, 116.0}, Case{20.0, 80.0}, Case{140.1, 70.05},
                 Case{174.0, 87.0}, Case{400.0, 100.0});
    CAPTURE(one.bpm);
    const Grid folded =
        ks::analysis::fold(Grid{.bpm = one.bpm, .first_beat = 1'234.5}, kDefaultBpmRange);
    CHECK_THAT(folded.bpm, WithinAbs(one.folded, 1e-9));
    CHECK(folded.first_beat == 1'234.5);

    CHECK_FALSE(BpmRange{.low = 0.0, .high = 175.0}.valid());
    CHECK_FALSE(BpmRange{.low = -60.0, .high = 175.0}.valid());
    CHECK_FALSE(BpmRange{.low = 90.0, .high = 175.0}.valid());
    CHECK(BpmRange{.low = 87.5, .high = 175.0}.valid());
    CHECK_FALSE(BpmRange{.low = 60.0, .high = std::numeric_limits<double>::infinity()}.valid());
    CHECK_FALSE(BpmRange{.low = std::numeric_limits<double>::quiet_NaN(), .high = 175.0}.valid());
}

TEST_CASE("Analysis: golden results", "[analysis-job][analyzer]") {
    // What the analyzers find in data/drums.flac, recorded when they were
    // built (specs/analysis-job/spec.md, criterion "Golden results"), the
    // same in the debug and release builds on Linux. A change here means a
    // change in an analyzer's output, and its version raised
    // (<ks/analysis/versions.h>).
    //
    // The beats and the grid are compared with the recorded ones only at the
    // version they were recorded at. At another, whose values aren't recorded
    // yet, they're checked against the fixture's own tempo and first beat
    // (specs/bpm-tuning/spec.md requirement 11).
    constexpr std::uint32_t kRecordedBeatsVersion = 1;
    struct Golden {
        double bpm = 0.0;
        double first_beat = 0.0;
        std::size_t beats = 0;
        std::uint64_t first = 0;
        std::uint64_t last = 0;
        std::uint64_t sum = 0;
        double integrated = 0.0;
        double range = 0.0;
        double true_peak = 0.0;
        std::array<std::uint64_t, 3> band_sums{};
        // The points at 1, 10, and 20 s.
        std::array<WaveformPoint, 3> points{};
    };
    // The fixture is at 126 BPM, with its first beat at 0.1 s: frame 4,410.
    const Golden golden{.bpm = 125.991079,
                        .first_beat = 4'419.555556,
                        .beats = 63,
                        .first = 4'608,
                        .last = 1'306'624,
                        .sum = 41'294'336,
                        .integrated = -17.142479,
                        .range = 0.492315,
                        .true_peak = -1.702208,
                        .band_sums = {142'121, 8'960, 14'963},
                        .points = {WaveformPoint{.low = 27, .mid = 1, .high = 0},
                                   WaveformPoint{.low = 23, .mid = 0, .high = 0},
                                   WaveformPoint{.low = 26, .mid = 1, .high = 0}}};

    const Signal drums = test::decoded(test::fixture("drums.flac"));
    REQUIRE(drums.rate == 44'100);
    REQUIRE(drums.frames() == 1'323'000);
    const Analysis found = test::analyze(drums);

    REQUIRE(found.grid.has_value());
    if (!found.grid) {
        return;
    }
    // The fixture's own tempo and first beat, for whoever records the values.
    CAPTURE(found.grid->bpm, found.grid->first_beat, test::kDrumsBpm,
            test::kDrumsFirstBeatSeconds * 44100.0);
    REQUIRE(!found.beats.empty());
    CAPTURE(found.beats.size(), found.beats.front(), found.beats.back());
    if (ks::analysis::kBeatsVersion == kRecordedBeatsVersion) {
        CHECK_THAT(found.grid->bpm, WithinAbs(golden.bpm, 0.001));
        CHECK_THAT(found.grid->first_beat, WithinAbs(golden.first_beat, 0.001));
        CHECK(found.beats.size() == golden.beats);
        CHECK(found.beats.front() == golden.first);
        CHECK(found.beats.back() == golden.last);
        CHECK(std::accumulate(found.beats.begin(), found.beats.end(), std::uint64_t{0}) ==
              golden.sum);
    } else {
        CHECK(octave_of(found.grid->bpm, test::kDrumsBpm, 0.05).has_value());
        // The fixture's lines, two for each beat, since the tempo may be
        // found at twice the true one.
        const double anchor = test::kDrumsFirstBeatSeconds * drums.rate;
        const double spacing = 0.5 * 60.0 / test::kDrumsBpm * drums.rate;
        const auto close = std::ranges::count_if(found.beats, [&](std::uint64_t beat) {
            return lattice_distance(static_cast<double>(beat), anchor, spacing) <=
                   0.02 * drums.rate;
        });
        CAPTURE(close);
        CHECK(static_cast<double>(close) >= 0.95 * static_cast<double>(found.beats.size()));
    }

    REQUIRE(found.loudness.integrated.has_value());
    REQUIRE(found.loudness.true_peak.has_value());
    CAPTURE(found.loudness.integrated, found.loudness.range, found.loudness.true_peak);
    CHECK_THAT(found.loudness.integrated.value_or(0.0), WithinAbs(golden.integrated, 0.01));
    CHECK_THAT(found.loudness.range, WithinAbs(golden.range, 0.01));
    CHECK_THAT(found.loudness.true_peak.value_or(0.0), WithinAbs(golden.true_peak, 0.01));

    REQUIRE(found.waveform.points.size() == 3'000);
    std::array<std::uint64_t, 3> sums{};
    for (const WaveformPoint& point : found.waveform.points) {
        sums = {sums[0] + point.low, sums[1] + point.mid, sums[2] + point.high};
    }
    CAPTURE(sums);
    std::size_t band = 0;
    for (const std::uint64_t sum : sums) {
        const auto expected = static_cast<double>(std::span{golden.band_sums}[band]);
        CHECK(expected > 0.0);
        CHECK(std::abs(static_cast<double>(sum) - expected) <= 0.001 * expected);
        ++band;
    }
    std::size_t which = 0;
    for (const std::size_t index : {std::size_t{100}, std::size_t{1'000}, std::size_t{2'000}}) {
        const WaveformPoint point = std::span{found.waveform.points}[index];
        const WaveformPoint expected = std::span{golden.points}[which];
        CAPTURE(index, point.low, point.mid, point.high);
        CHECK(std::abs(point.low - expected.low) <= 1);
        CHECK(std::abs(point.mid - expected.mid) <= 1);
        CHECK(std::abs(point.high - expected.high) <= 1);
        CHECK(point != WaveformPoint{});
        ++which;
    }
}
