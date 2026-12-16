// SPDX-License-Identifier: GPL-3.0-or-later
// The analysis cache's fuzz target's checks (cache_checks.h), run in every
// preset on inputs made here: so that they compile and lint everywhere, and
// so that what they check holds before a fuzzer looks for where it doesn't.

#include <ks/ipc/analysis_segment.h>
#include <ks/library/analysis_cache.h>

#include "cache_checks.h"
#include <catch2/catch_test_macros.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace {

namespace library = ks::library;
using ks::analysis_storage::test::bytes_of;
using ks::analysis_storage::test::cache_checks_hold;
using ks::analysis_storage::test::header_bytes;

/// An input whose file is `file`, expected to match the header it describes.
std::vector<std::byte> own(const std::string& file) {
    std::vector<std::byte> input{std::byte{1}};
    for (const char c : file) {
        input.push_back(static_cast<std::byte>(c));
    }
    return input;
}

/// An input whose file is `file`, expected to match `expected`.
std::vector<std::byte> against(const library::CacheHeader& expected, const std::string& file) {
    // The first 64 bytes stand in for a header's first 64.
    const std::string header = header_bytes(expected, 441).substr(0, 64);
    std::vector<std::byte> input{std::byte{0}};
    for (const char c : header + file) {
        input.push_back(static_cast<std::byte>(c));
    }
    return input;
}

library::CacheContents track() {
    library::CacheContents contents;
    contents.hash.fill(0x5A);
    contents.hash_version = 2;
    contents.beats_version = 1;
    contents.waveform_version = 1;
    contents.sample_rate = 44'100;
    contents.frames = 44'100;
    contents.beats = {0, 22'050, 44'099};
    contents.points.resize(100, ks::ipc::WaveformPoint{.low = 1, .mid = 2, .high = 3});
    return contents;
}

} // namespace

TEST_CASE("Analysis storage: the fuzz target's checks", "[analysis-storage][fuzz]") {
    CHECK(cache_checks_hold({}));
    const library::CacheContents good = track();
    const std::string bytes = bytes_of(good);

    // A good file, its own header and the one expected; then cut short,
    // grown, with beats that go backwards, and against another track.
    CHECK(cache_checks_hold(own(bytes)));
    CHECK(cache_checks_hold(against(library::header_of(good), bytes)));
    CHECK(cache_checks_hold(own(bytes.substr(0, bytes.size() - 1))));
    CHECK(cache_checks_hold(own(bytes + "x")));
    library::CacheContents backwards = good;
    backwards.beats = {22'050, 0, 44'099};
    CHECK(cache_checks_hold(own(bytes_of(backwards))));
    library::CacheHeader other = library::header_of(good);
    other.frames = 44'000;
    CHECK(cache_checks_hold(against(other, bytes)));
    // Counts that would overflow.
    library::CacheHeader huge = library::header_of(good);
    huge.beats = std::uint64_t{1} << 61U;
    CHECK(cache_checks_hold(own(header_bytes(huge, 441) + bytes.substr(72 + (8 * 3)))));
}
