// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// A cache file's bytes as specs/analysis-storage/spec.md requirement 7 lays
// them out, written by the tests themselves, and the checks of the cache
// file's fuzz target (requirement 31), which "Analysis storage: the fuzz
// target's checks" also runs in every preset. No test framework, so the fuzz
// target can use it.

#include <ks/ipc/analysis_segment.h>
#include <ks/library/analysis_cache.h>

#include <unistd.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <expected>
#include <filesystem>
#include <fstream>
#include <span>
#include <string>
#include <vector>

namespace ks::analysis_storage::test {

/// Appends `value` to `out`, little-endian, in `bytes` bytes.
inline void put(std::string& out, std::uint64_t value, std::size_t bytes) {
    for (std::size_t i = 0; i < bytes; ++i) {
        out += static_cast<char>((value >> (8U * i)) & 0xFFU);
    }
}

/// A header's 72 bytes, with `frames_per_point` as given.
inline std::string header_bytes(const library::CacheHeader& header,
                                std::uint32_t frames_per_point) {
    std::string out{library::kCacheMagic.begin(), library::kCacheMagic.end()};
    put(out, library::kCacheLayoutVersion, 4);
    for (const std::uint8_t byte : header.hash) {
        out += static_cast<char>(byte);
    }
    put(out, header.hash_version, 4);
    put(out, header.beats_version, 4);
    put(out, header.waveform_version, 4);
    put(out, header.sample_rate, 4);
    put(out, header.frames, 8);
    put(out, header.beats, 8);
    put(out, header.points, 8);
    put(out, frames_per_point, 4);
    put(out, 0, 4);
    return out;
}

/// The bytes of a cache file holding `contents`, as requirement 7 lays them
/// out.
inline std::string bytes_of(const library::CacheContents& contents) {
    const library::CacheHeader header{.hash = contents.hash,
                                      .hash_version = contents.hash_version,
                                      .beats_version = contents.beats_version,
                                      .waveform_version = contents.waveform_version,
                                      .sample_rate = contents.sample_rate,
                                      .frames = contents.frames,
                                      .beats = contents.beats.size(),
                                      .points = contents.points.size()};
    std::string out = header_bytes(header, ipc::waveform_frames_per_point(contents.sample_rate));
    for (const std::uint64_t beat : contents.beats) {
        put(out, beat, 8);
    }
    for (const ipc::WaveformPoint& point : contents.points) {
        out += static_cast<char>(point.low);
        out += static_cast<char>(point.mid);
        out += static_cast<char>(point.high);
    }
    return out;
}

/// Writes `bytes` at `path`, making its folder.
inline bool write_bytes(const std::filesystem::path& path, const std::string& bytes) {
    std::error_code error;
    std::filesystem::create_directories(path.parent_path(), error);
    std::ofstream out{path, std::ios::binary | std::ios::trunc};
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    return static_cast<bool>(out);
}

/// Reads a little-endian number of `bytes` bytes at `offset` in `in`.
inline std::uint64_t get(std::span<const std::byte> in, std::size_t offset, std::size_t bytes) {
    std::uint64_t value = 0;
    for (std::size_t i = 0; i < bytes; ++i) {
        value |= std::to_integer<std::uint64_t>(in[offset + i]) << (8U * i);
    }
    return value;
}

/// The header that `in`, at least 64 bytes long, describes: the hash, then
/// the hash version, the versions, the rate, the frames, and the counts, in
/// the layout's order from offset 8.
inline library::CacheHeader header_from(std::span<const std::byte> in) {
    library::CacheHeader header;
    for (std::size_t i = 0; i < header.hash.size(); ++i) {
        std::span{header.hash}[i] = std::to_integer<std::uint8_t>(in[8 + i]);
    }
    header.hash_version = static_cast<std::uint32_t>(get(in, 24, 4));
    header.beats_version = static_cast<std::uint32_t>(get(in, 28, 4));
    header.waveform_version = static_cast<std::uint32_t>(get(in, 32, 4));
    header.sample_rate = static_cast<std::uint32_t>(get(in, 36, 4));
    header.frames = get(in, 40, 8);
    header.beats = get(in, 48, 8);
    header.points = get(in, 56, 8);
    return header;
}

/// A folder of its own for the fuzz target's files, made once.
inline const std::filesystem::path& fuzz_folder() {
    static const std::filesystem::path kFolder = [] {
        std::string pattern =
            (std::filesystem::temp_directory_path() / "ks-cache-fuzz-XXXXXX").string();
        if (::mkdtemp(pattern.data()) == nullptr) {
            std::abort();
        }
        return std::filesystem::path{pattern};
    }();
    return kFolder;
}

/// Requirement 31's checks, for one input. Its first byte chooses what the
/// file is expected to match: with its low bit set, and at least 72 bytes
/// after it, the header the file itself describes; otherwise the 64 bytes
/// after the first, read as a header is from offset 8, and the file is what
/// follows them. The file is written at the expected track's path in a
/// folder of the target's own. check_cache_file() and read_cache_file() must
/// agree on whether it matches, and what read_cache_file() accepts must have
/// the expected header, beats that increase strictly and are below the
/// frames, the points the frames have, and be the file's bytes exactly.
inline bool cache_checks_hold(std::span<const std::byte> input) {
    if (input.empty()) {
        return true;
    }
    const bool own_header = (std::to_integer<unsigned>(input[0]) & 1U) != 0;
    std::span<const std::byte> file = input.subspan(1);
    library::CacheHeader expected;
    if (own_header) {
        if (file.size() < library::kCacheHeaderSize) {
            return true;
        }
        expected = header_from(file);
    } else {
        if (file.size() < 64) {
            return true;
        }
        // The first 64 bytes of `file` stand in for offsets 0 to 63.
        expected = header_from(file);
        file = file.subspan(64);
    }

    const std::filesystem::path& folder = fuzz_folder();
    const std::filesystem::path path =
        library::cache_file_path(folder, expected.hash, expected.hash_version);
    std::string bytes;
    bytes.reserve(file.size());
    for (const std::byte byte : file) {
        bytes += static_cast<char>(std::to_integer<unsigned char>(byte));
    }
    if (path.empty() || !write_bytes(path, bytes)) {
        return false;
    }
    const std::expected<void, std::string> checked = library::check_cache_file(folder, expected);
    const std::expected<library::CacheContents, std::string> read =
        library::read_cache_file(folder, expected);
    std::error_code ignored;
    std::filesystem::remove(path, ignored);
    if (!read) {
        return true;
    }
    if (!checked) {
        return false;
    }
    const library::CacheContents& got = *read;
    if (library::header_of(got) != expected || got.beats.size() != expected.beats ||
        got.points.size() != expected.points) {
        return false;
    }
    if (got.sample_rate == 0 ||
        got.points.size() !=
            ipc::waveform_points(got.frames, ipc::waveform_frames_per_point(got.sample_rate))) {
        return false;
    }
    for (std::size_t i = 0; i < got.beats.size(); ++i) {
        if (got.beats[i] >= got.frames || (i > 0 && got.beats[i] <= got.beats[i - 1])) {
            return false;
        }
    }
    return bytes_of(got) == bytes;
}

} // namespace ks::analysis_storage::test
