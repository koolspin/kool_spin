// SPDX-License-Identifier: GPL-3.0-or-later
// The analysis-job fuzz targets' checks (analysis_checks.h), run in every
// preset on inputs made here: so that they compile and lint everywhere, and
// so that what they check holds before a fuzzer looks for where it doesn't.

#include "analysis_checks.h"
#include <catch2/catch_test_macros.hpp>

#include <bit>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <vector>

namespace {

/// Appends `value`'s bytes to `input`.
template <typename T>
void append(std::vector<std::byte>& input, T value) {
    const auto bytes = std::bit_cast<std::array<std::byte, sizeof(T)>>(value);
    input.insert(input.end(), bytes.begin(), bytes.end());
}

} // namespace

TEST_CASE("Analysis: the fuzz targets' checks", "[analysis-job][fuzz]") {
    SECTION("the analyzer") {
        CHECK(ks::analysis_job::test::analyzer_checks_hold({}));
        for (std::uint8_t rate = 0; rate < 6; ++rate) {
            std::vector<std::byte> input;
            append(input, rate);
            append(input, std::uint32_t{0x1F3A'0B57U});
            for (int i = 0; i < 4'000; ++i) {
                float value = static_cast<float>(i % 50) / 50.0F;
                if (i % 97 == 0) {
                    value = std::numeric_limits<float>::quiet_NaN();
                } else if (i % 101 == 0) {
                    value = std::numeric_limits<float>::infinity();
                } else if (i % 103 == 0) {
                    value = 1e30F;
                } else if (i % 107 == 0) {
                    value = std::numeric_limits<float>::denorm_min();
                }
                append(input, value);
            }
            CAPTURE(rate);
            CHECK(ks::analysis_job::test::analyzer_checks_hold(input));
        }
    }

    SECTION("the segment") {
        CHECK(ks::analysis_job::test::segment_checks_hold({}));
        // Increasing beats, beats that go backwards, and beats past the end.
        for (const std::vector<std::uint64_t>& beats :
             {std::vector<std::uint64_t>{1, 2, 3}, std::vector<std::uint64_t>{3, 2, 1},
              std::vector<std::uint64_t>{1, 2, 50'000}}) {
            std::vector<std::byte> input;
            append(input, std::uint32_t{10'000});
            append(input, static_cast<std::uint16_t>(beats.size()));
            for (const std::uint64_t beat : beats) {
                append(input, beat);
            }
            CHECK(ks::analysis_job::test::segment_checks_hold(input));
        }
    }
}
