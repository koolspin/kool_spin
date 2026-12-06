// SPDX-License-Identifier: GPL-3.0-or-later
// Smoke test for xxHash (ADR 0004 §4): XXH3-128, which identifies a track by
// its audio, gives the same result in one call or in pieces, and on every
// platform.

#include <xxhash.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace {

struct Free {
    void operator()(XXH3_state_t* state) const noexcept { XXH3_freeState(state); }
};

/// `size` bytes of a fixed pattern.
std::vector<std::uint8_t> bytes(std::size_t size) {
    std::vector<std::uint8_t> data(size);
    std::uint32_t x = 2'463'534'242U;
    for (std::uint8_t& byte : data) {
        x ^= x << 13U;
        x ^= x >> 17U;
        x ^= x << 5U;
        byte = static_cast<std::uint8_t>(x);
    }
    return data;
}

/// The hash of `data`, fed to a streaming state `piece` bytes at a time.
XXH128_hash_t streamed(std::span<const std::uint8_t> data, std::size_t piece) {
    const std::unique_ptr<XXH3_state_t, Free> state{XXH3_createState()};
    REQUIRE(state != nullptr);
    REQUIRE(XXH3_128bits_reset(state.get()) == XXH_OK);
    bool updated = true;
    for (std::size_t at = 0; at < data.size(); at += piece) {
        const std::span<const std::uint8_t> part =
            data.subspan(at, std::min(piece, data.size() - at));
        updated = updated && XXH3_128bits_update(state.get(), part.data(), part.size()) == XXH_OK;
    }
    REQUIRE(updated);
    return XXH3_128bits_digest(state.get());
}

bool same(XXH128_hash_t a, XXH128_hash_t b) {
    return XXH128_isEqual(a, b) != 0;
}

/// xxHash's own test buffer (fillTestBuffer() in its tests/sanity_test.c).
std::vector<std::uint8_t> sanity_buffer(std::size_t size) {
    constexpr std::uint64_t kPrime32 = 2'654'435'761U;
    constexpr std::uint64_t kPrime64 = 11'400'714'785'074'694'797U;
    std::vector<std::uint8_t> data(size);
    std::uint64_t generator = kPrime32;
    for (std::uint8_t& byte : data) {
        byte = static_cast<std::uint8_t>(generator >> 56U);
        generator *= kPrime64;
    }
    return data;
}

struct KnownAnswer {
    std::size_t length;
    std::uint64_t high64;
    std::uint64_t low64;

    [[nodiscard]] XXH128_hash_t hash() const noexcept { return {.low64 = low64, .high64 = high64}; }
};

} // namespace

TEST_CASE("xxHash: XXH3-128 in one call, in pieces, and everywhere", "[deps][xxhash]") {
    INFO("xxHash " << XXH_versionNumber());
    // The header and the library agree.
    CHECK(XXH_versionNumber() == XXH_VERSION_NUMBER);

    const std::vector<std::uint8_t> data = bytes(100'003);
    const XXH128_hash_t whole = XXH3_128bits(data.data(), data.size());

    SECTION("pieces of any size give the same hash") {
        for (const std::size_t piece : {1UZ, 7UZ, 4'096UZ, 65'537UZ, data.size()}) {
            CAPTURE(piece);
            CHECK(same(streamed(data, piece), whole));
        }
    }

    SECTION("one changed byte changes it") {
        std::vector<std::uint8_t> changed = data;
        std::span{changed}[50'000] ^= 1U;
        CHECK_FALSE(same(XXH3_128bits(changed.data(), changed.size()), whole));
    }

    SECTION("xxHash's own known answers") {
        // From xxHash 0.8.4's tests/sanity_test_vectors.h (seed 0), which
        // cover its short, medium, and long input paths. High half first, as
        // xxh128sum prints them. The database stores
        // these hashes, so they must not differ between platforms.
        const std::vector<std::uint8_t> sanity = sanity_buffer(4'096);
        for (const KnownAnswer& known : {
                 KnownAnswer{
                     .length = 0, .high64 = 0x99AA06D3014798D8ULL, .low64 = 0x6001C324468D497FULL},
                 KnownAnswer{
                     .length = 1, .high64 = 0xA6CD5E9392000F6AULL, .low64 = 0xC44BDFF4074EECDBULL},
                 KnownAnswer{.length = 222,
                             .high64 = 0x337E09641B948717ULL,
                             .low64 = 0xF1AEBD597CEC6B3AULL},
                 KnownAnswer{.length = 2'048,
                             .high64 = 0xF736557FD47073A5ULL,
                             .low64 = 0xDD59E2C3A5F038E0ULL},
                 KnownAnswer{.length = 2'240,
                             .high64 = 0xCCB134FBFA7CE49DULL,
                             .low64 = 0x6E73A90539CF2948ULL},
                 KnownAnswer{.length = 4'096,
                             .high64 = 0xB9CFAEA2CA5626A4ULL,
                             .low64 = 0xE91206429D1F48F9ULL},
             }) {
            CAPTURE(known.length);
            const std::span<const std::uint8_t> input = std::span{sanity}.first(known.length);
            CHECK(same(XXH3_128bits(input.data(), input.size()), known.hash()));
            CHECK(same(streamed(input, 100), known.hash()));
        }
    }
}
