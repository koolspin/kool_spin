// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Shared by specs/bpm-evaluation/spec.md's acceptance tests: editing a
// results file's lines, running ks_bpm_eval, rendering a synthetic track, and
// writing a WAV file.

#include "library_support.h"
#include "synthetic.h"
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ks::bpm_evaluation::test {

namespace fs = std::filesystem;

inline constexpr std::string_view kBpmEvalPath = KS_BPM_EVAL_PATH;
inline constexpr std::string_view kDataPath = KS_BPM_EVALUATION_DATA;

/// `text` with its line `number` (from 1) replaced by `line`, which may hold
/// several lines, or removed if it's none.
inline std::string replace_line(const std::string& text, int number,
                                const std::optional<std::string>& line) {
    std::string result;
    int current = 0;
    std::string::size_type start = 0;
    while (start < text.size()) {
        ++current;
        std::string::size_type end = text.find('\n', start);
        end = end == std::string::npos ? text.size() : end + 1;
        if (current == number) {
            if (line) {
                result += *line + '\n';
            }
        } else {
            result += text.substr(start, end - start);
        }
        start = end;
    }
    return result;
}

/// Runs ks_bpm_eval with `args`, and waits for it.
inline library_core::test::Finished run_eval(const fs::path& scratch,
                                             const std::vector<std::string>& args) {
    return library_core::test::finished(scratch, kBpmEvalPath, args);
}

/// The synthetic track named `name`.
inline SyntheticTrack synthetic_track(std::string_view name) {
    for (const SyntheticTrack& track : synthetic_set()) {
        if (track.name == name) {
            return track;
        }
    }
    FAIL("no synthetic track " << name);
    return {};
}

/// Every sample of `track`, with `voices`, read `block` frames at a time:
/// interleaved stereo.
inline std::vector<float> render(const SyntheticTrack& track, unsigned voices = voice::kAll,
                                 std::size_t block = 4'096) {
    SyntheticSource source{track, voices};
    std::vector<float> samples;
    samples.reserve(static_cast<std::size_t>(track.frames()) * 2);
    std::vector<float> buffer(block * 2);
    while (true) {
        const std::size_t frames = source.read(buffer);
        if (frames == 0) {
            return samples;
        }
        samples.insert(samples.end(), buffer.begin(),
                       buffer.begin() + static_cast<std::ptrdiff_t>(frames * 2));
    }
}

/// FNV-1a of the bits of `count` frames of `source`'s samples, read `block`
/// frames at a time.
inline std::uint64_t sample_hash(SyntheticSource source, std::uint64_t count, std::size_t block) {
    std::uint64_t value = 0xcbf2'9ce4'8422'2325ULL;
    std::vector<float> buffer(block * 2);
    while (count > 0) {
        const auto want = static_cast<std::size_t>(std::min<std::uint64_t>(count, block));
        const std::size_t frames = source.read(std::span{buffer}.first(want * 2));
        if (frames == 0) {
            break;
        }
        for (const float sample : std::span{buffer}.first(frames * 2)) {
            value = (value ^ std::bit_cast<std::uint32_t>(sample)) * 0x100'0000'01b3ULL;
        }
        count -= frames;
    }
    return value;
}

/// Writes a 32-bit float stereo WAV file of interleaved `samples`.
inline void write_wav(const fs::path& path, std::uint32_t rate, std::span<const float> samples) {
    std::string bytes;
    const auto put = [&](std::uint32_t value, int size) {
        for (int n = 0; n < size; ++n) {
            bytes += static_cast<char>((value >> (8U * static_cast<unsigned>(n))) & 0xffU);
        }
    };
    const auto data = static_cast<std::uint32_t>(samples.size() * 4);
    bytes += "RIFF";
    put(36 + data, 4);
    bytes += "WAVEfmt ";
    put(16, 4);
    put(3, 2); // IEEE float
    put(2, 2);
    put(rate, 4);
    put(rate * 8, 4);
    put(8, 2);
    put(32, 2);
    bytes += "data";
    put(data, 4);
    for (const float sample : samples) {
        put(std::bit_cast<std::uint32_t>(sample), 4);
    }
    std::ofstream out{path, std::ios::binary};
    out << bytes;
    REQUIRE(out.good());
}

} // namespace ks::bpm_evaluation::test
