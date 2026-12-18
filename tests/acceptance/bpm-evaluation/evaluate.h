// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// ks_bpm_eval (specs/bpm-evaluation/spec.md requirements 2 to 5, 14 to 16,
// and 22): everything but main(), so that tests can call it.

#include <ks/analysis/grid.h>

#include "results.h"

#include <expected>
#include <filesystem>
#include <optional>
#include <ostream>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ks::bpm_evaluation {

/// A GiantSteps track: its name, its tempo (none for the three without
/// one), and its MP3's MD5.
struct Annotation {
    std::string name;
    std::optional<double> tempo;
    std::string md5;
};

/// Reads annotations.tsv, or says which line is wrong.
[[nodiscard]] std::expected<std::vector<Annotation>, std::string>
read_annotations(const std::filesystem::path& path);

/// The command line.
struct Options {
    enum class Set : std::uint8_t { Synthetic, GiantSteps };

    bool help = false;
    Set set = Set::Synthetic;
    std::filesystem::path audio;
    unsigned jobs = 1;
    std::optional<std::filesystem::path> baseline;
    std::optional<std::filesystem::path> write;
    analysis::BpmRange range;
    std::vector<std::string> only;
};

/// Reads the arguments after the program's name, or says what's wrong with
/// them, in one line.
[[nodiscard]] std::expected<Options, std::string>
parse_options(std::span<const std::string_view> args);

/// The usage text.
[[nodiscard]] std::string usage();

/// The ranges the range table lists (requirement 22): 60-120 to 100-200.
[[nodiscard]] std::vector<analysis::BpmRange> table_ranges();

/// Runs ks_bpm_eval with `args`, and returns its status: 0 if every track
/// was analyzed and no score dropped, 1 otherwise, and 2 for a usage error or
/// a damaged file. `data` is the folder that holds giantsteps/.
int run(std::span<const std::string_view> args, const std::filesystem::path& data,
        std::ostream& out, std::ostream& err);

} // namespace ks::bpm_evaluation
