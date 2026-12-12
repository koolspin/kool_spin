// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Shared by the hash-check acceptance tests (specs/hash-check/spec.md):
// the read-job fixtures, running ks-hash-check, and reading its report.

#include "library_support.h"
#include "read_support.h"
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ks::hash_check::test {

namespace fs = std::filesystem;

inline constexpr std::string_view kHashCheckPath = KS_HASH_CHECK_PATH;

/// Every audio fixture that data/make.sh writes for the read-job tests.
inline constexpr std::array<std::string_view, 12> kAllFixtures{
    "tone.mp3",       "tone.flac",     "tone.ogg", "tone.opus", "tone_flac.oga",
    "tone_aac.m4a",   "tone_alac.m4a", "tone.wav", "tone.aiff", "tone_aac_faststart.m4a",
    "tone_copy.flac", "tone_copy.ogg"};

/// Runs ks-hash-check with `args`, and waits for it.
inline library_core::test::Finished run_check(const fs::path& scratch,
                                              const std::vector<std::string>& args) {
    return library_core::test::finished(scratch, kHashCheckPath, args);
}

/// The lines of `out` that begin with `prefix`.
inline std::vector<std::string> lines_starting(const std::string& out, std::string_view prefix) {
    std::vector<std::string> found;
    for (const std::string& line : library_core::test::lines_of(out)) {
        if (line.starts_with(prefix)) {
            found.push_back(line);
        }
    }
    return found;
}

/// The value of the summary's line `<key>: <value>`, if it has one.
inline std::optional<std::string> summary_value(const std::string& out, std::string_view key) {
    const std::string prefix = std::string{key} + ": ";
    for (const std::string& line : library_core::test::lines_of(out)) {
        if (line.starts_with(prefix)) {
            return line.substr(prefix.size());
        }
    }
    return std::nullopt;
}

/// The summary's `shapes:` value, `<shape> <n>/<changed>, ...`, as a map
/// from each shape to its two counts. Empty for `none`, or if it can't be
/// read.
inline std::map<std::string, std::pair<int, int>> shape_counts(const std::string& out) {
    std::map<std::string, std::pair<int, int>> counts;
    const std::optional<std::string> value = summary_value(out, "shapes");
    if (!value || *value == "none") {
        return counts;
    }
    std::string::size_type start = 0;
    while (start < value->size()) {
        std::string::size_type end = value->find(", ", start);
        if (end == std::string::npos) {
            end = value->size();
        }
        const std::string item = value->substr(start, end - start);
        const std::string::size_type space = item.find(' ');
        const std::string::size_type slash = item.find('/');
        if (space != std::string::npos && slash != std::string::npos && slash > space) {
            counts[item.substr(0, space)] = {std::stoi(item.substr(space + 1, slash - space - 1)),
                                             std::stoi(item.substr(slash + 1))};
        }
        start = end + 2;
    }
    return counts;
}

/// Every regular file under `folder`, with its bytes and modification time.
using Snapshot = std::map<fs::path, std::pair<std::string, fs::file_time_type>>;

inline Snapshot snapshot_of(const fs::path& folder) {
    Snapshot files;
    for (const fs::directory_entry& entry : fs::recursive_directory_iterator{folder}) {
        if (entry.is_regular_file() && !entry.is_symlink()) {
            files[entry.path()] = {library_core::test::bytes_of(entry.path()).value_or(""),
                                   fs::last_write_time(entry.path())};
        }
    }
    return files;
}

} // namespace ks::hash_check::test
