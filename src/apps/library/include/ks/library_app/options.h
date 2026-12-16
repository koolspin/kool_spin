// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// ks-library's command line (specs/library-core/spec.md requirements 23,
/// 24, and 26; specs/library-jobs/spec.md requirement 17;
/// specs/analysis-job/spec.md requirement 27; specs/analysis-storage/spec.md
/// requirement 21), parsed without
/// touching the file system or the environment, so it can be fuzzed.

#include <ks/library/search.h>

#include <cstddef>
#include <expected>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace ks::library_app {

/// `folder add <path>`.
struct FolderAdd {
    /// Absolute: the argument resolved against the working directory,
    /// lexically, without following symbolic links. add_music_folder()
    /// makes it canonical.
    std::filesystem::path path;
};

/// `folder remove <path>`.
struct FolderRemove {
    /// Absolute: the argument resolved against the working directory,
    /// lexically, without following symbolic links, as requirement 21 says.
    std::filesystem::path path;
};

/// `folder list [--long]`.
struct FolderList {
    bool long_format = false;
};

/// `read <file>...`.
struct ReadFiles {
    /// As given on the command line, which is how they're printed: at least
    /// one, none of them empty. A relative one is relative to the working
    /// directory.
    std::vector<std::string> files;
};

/// `analyze-file [--beats] [--waveform] <file>...`
/// (specs/analysis-job/spec.md requirement 27).
struct AnalyzeFiles {
    /// As for ReadFiles: as given, at least one, none of them empty.
    std::vector<std::string> files;
    /// `--beats`: print every beat.
    bool beats = false;
    /// `--waveform`: print every waveform point.
    bool waveform = false;
};

/// `scan [--full] [<folder>...]` (specs/scanner/spec.md requirement 25).
struct ScanFolders {
    bool full = false;
    /// Absolute: each argument resolved against the working directory,
    /// lexically, as for FolderRemove. Empty: every music folder.
    std::vector<std::filesystem::path> folders;
};

/// `analyze [--all] [<folder>...]` (specs/analysis-storage/spec.md
/// requirement 21).
struct AnalyzeTracks {
    bool all = false;
    /// Absolute: each argument resolved against the working directory,
    /// lexically, as for ScanFolders. Empty: every music folder.
    std::vector<std::filesystem::path> folders;
};

/// `search [--limit <n>] [<word>...]` (specs/search/spec.md requirement 14).
struct SearchFiles {
    /// The words, joined with one space each: valid UTF-8, of at most
    /// library::kMaxSearchQuerySize bytes.
    std::string query;
    /// From 1 to library::kMaxSearchLimit.
    std::size_t limit = library::kDefaultSearchLimit;
};

/// `--help`.
struct Help {};

using Request = std::variant<FolderAdd, FolderRemove, FolderList, ReadFiles, ScanFolders,
                             SearchFiles, AnalyzeFiles, AnalyzeTracks, Help>;

/// A parsed command line.
struct Invocation {
    /// `--library-dir`'s value, made absolute against the working directory;
    /// nothing for the default folder.
    std::optional<std::filesystem::path> library_dir;
    /// `--runtime-dir`'s value, made absolute against the working directory:
    /// only with ReadFiles, AnalyzeFiles, ScanFolders, and AnalyzeTracks.
    /// Nothing for the default directory.
    std::optional<std::filesystem::path> runtime_dir = std::nullopt;
    /// `--cache-dir`'s value, made absolute against the working directory:
    /// only with AnalyzeTracks. Nothing for the default folder.
    std::optional<std::filesystem::path> cache_dir = std::nullopt;
    Request request;
};

/// Parses `args` (without the program name). `cwd` resolves relative paths.
/// Returns why not for a usage error: the text is one line, without the
/// `ks-library: ` prefix.
[[nodiscard]] std::expected<Invocation, std::string> parse(std::span<const std::string_view> args,
                                                           const std::filesystem::path& cwd);

/// The usage text for `--help`.
[[nodiscard]] std::string usage();

} // namespace ks::library_app
