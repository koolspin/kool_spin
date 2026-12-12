// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// ks-hash-check's command line (specs/hash-check/spec.md requirement 4).

#include <expected>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace ks::hash_check_app {

/// `--help`.
struct Help {};

/// `retag <folder>...`: retag copies of every file, and compare their hashes
/// with the originals' (requirements 7 to 9).
struct Retag {
    std::vector<std::filesystem::path> folders;
};

/// `compare <before> <after>`: compare each file with the one at the same
/// relative path (requirement 10).
struct Compare {
    std::filesystem::path before;
    std::filesystem::path after;
};

/// What the command line asks for.
struct Invocation {
    std::variant<Help, Retag, Compare> request;
    /// `--temp-dir`: the folder for the copies; the system's temporary
    /// folder if missing.
    std::optional<std::filesystem::path> temp_dir;
};

/// Parses the arguments after the program's name. A usage error's text, in
/// one line, without the `ks-hash-check: ` prefix. Doesn't look at the file
/// system: run() checks that the folders are directories.
[[nodiscard]] std::expected<Invocation, std::string>
parse_args(std::span<const std::string_view> args);

/// The usage text that `--help` prints.
[[nodiscard]] std::string usage();

} // namespace ks::hash_check_app
