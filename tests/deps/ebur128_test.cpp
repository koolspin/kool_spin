// SPDX-License-Identifier: GPL-3.0-or-later
// Smoke test for libebur128 (ADR 0004 §8): EBU Tech 3341's first test signal
// measures as the standard says it should.

#include <ebur128.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <cmath>
#include <cstddef>
#include <memory>
#include <numbers>
#include <vector>

namespace {

using Catch::Matchers::WithinAbs;

struct Destroy {
    void operator()(ebur128_state* state) const noexcept { ebur128_destroy(&state); }
};
using State = std::unique_ptr<ebur128_state, Destroy>;

/// `seconds` of a stereo sine, both channels the same, interleaved.
std::vector<float> stereo_sine(double frequency_hz, double amplitude, unsigned rate,
                               double seconds) {
    const auto frames = static_cast<std::size_t>(std::lround(seconds * rate));
    std::vector<float> samples;
    samples.reserve(frames * 2);
    for (std::size_t n = 0; n < frames; ++n) {
        const double phase = 2.0 * std::numbers::pi * frequency_hz * static_cast<double>(n) / rate;
        const auto sample = static_cast<float>(amplitude * std::sin(phase));
        samples.push_back(sample);
        samples.push_back(sample);
    }
    return samples;
}

double decibels(double linear) {
    return 20.0 * std::log10(linear);
}

} // namespace

TEST_CASE("libebur128: a 1 kHz sine at -23 dBFS is -23 LUFS", "[deps][ebur128]") {
    // EBU Tech 3341, test 1: a stereo 1 kHz sine at -23 dBFS for 20 s
    // measures -23.0 LUFS, within 0.1 LU.
    constexpr unsigned kRate = 48'000;
    const double amplitude = std::pow(10.0, -23.0 / 20.0);
    const std::vector<float> samples = stereo_sine(1'000.0, amplitude, kRate, 20.0);

    const State state{
        ebur128_init(2, kRate, EBUR128_MODE_I | EBUR128_MODE_LRA | EBUR128_MODE_TRUE_PEAK)};
    REQUIRE(state != nullptr);
    REQUIRE(ebur128_add_frames_float(state.get(), samples.data(), samples.size() / 2) ==
            EBUR128_SUCCESS);

    double integrated = 0.0;
    REQUIRE(ebur128_loudness_global(state.get(), &integrated) == EBUR128_SUCCESS);
    CHECK_THAT(integrated, WithinAbs(-23.0, 0.1));

    // A steady tone's loudness doesn't range.
    double range = -1.0;
    REQUIRE(ebur128_loudness_range(state.get(), &range) == EBUR128_SUCCESS);
    CHECK_THAT(range, WithinAbs(0.0, 0.1));

    // Its true peak is its amplitude.
    for (unsigned channel = 0; channel < 2; ++channel) {
        double peak = 0.0;
        REQUIRE(ebur128_true_peak(state.get(), channel, &peak) == EBUR128_SUCCESS);
        CHECK_THAT(decibels(peak), WithinAbs(-23.0, 0.2));
    }
}
