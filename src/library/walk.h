// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// Private to ks::library: walking one music folder (specs/scanner/spec.md
/// requirements 6 to 9 and 21). The walk reads the file system only; it
/// opens folders, never files, and touches no database.

#include <sys/stat.h>

#include <climits>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ks::library::detail {

/// The longest full path a music file may have (requirement 7): the longest
/// the system opens in one call. PATH_MAX counts the terminating NUL, so
/// it's 4,095 bytes on Linux, and 1,023 on macOS.
inline constexpr std::size_t kMaxFullPath = static_cast<std::size_t>(PATH_MAX) - 1;

/// A file's status (requirement 9): its size, and its modification and
/// status-change times in nanoseconds since the Unix epoch.
struct FileStatus {
    std::int64_t size = 0;
    std::int64_t mtime_ns = 0;
    std::int64_t ctime_ns = 0;

    friend bool operator==(const FileStatus&, const FileStatus&) = default;
};

/// The status in `info`, from stat() or fstat().
[[nodiscard]] FileStatus status_of(const struct stat& info) noexcept;

/// A music file the walk found.
struct FoundFile {
    /// Relative to the music folder, with '/' between components.
    std::string path;
    FileStatus status;
};

/// Why a music file's name is skipped (requirement 7).
enum class SkipReason : std::uint8_t {
    /// Its relative path isn't valid UTF-8.
    NotUtf8,
    /// Its relative path has a control character (U+0000–U+001F, U+007F).
    ControlCharacter,
    /// Its full path is longer than kMaxFullPath.
    TooLong,
};

/// A music file whose name is skipped.
struct SkippedName {
    /// Relative to the music folder, as the file system gives it.
    std::string path;
    SkipReason reason = SkipReason::NotUtf8;
};

/// A subfolder that couldn't be listed, or a music file whose status
/// couldn't be taken (requirement 21).
struct WalkProblem {
    /// Relative to the music folder, as the file system gives it.
    std::string path;
    /// The error's text.
    std::string error;
};

/// What walking a music folder found. Every list is sorted by the bytes of
/// its relative paths.
struct FolderWalk {
    std::vector<FoundFile> files;
    std::vector<SkippedName> skipped;
    /// Subfolders that couldn't be listed, entirely or in part.
    std::vector<WalkProblem> unlisted;
    /// Music files whose status couldn't be taken.
    std::vector<WalkProblem> unstatable;

    /// Whether every subfolder was listed and every music file's status
    /// taken.
    [[nodiscard]] bool whole() const noexcept { return unlisted.empty() && unstatable.empty(); }
};

/// The music folder itself couldn't be opened as a folder.
struct WalkFailure {
    /// The error's text.
    std::string error;
};

/// Whether `name`, a file name, ends in one of requirement 6's extensions,
/// in any case, with something before the dot.
[[nodiscard]] bool has_music_extension(std::string_view name) noexcept;

/// Whether `text` is valid UTF-8: no overlong forms, surrogates, or code
/// points above U+10FFFF.
[[nodiscard]] bool valid_utf8(std::string_view text) noexcept;

/// Why requirement 7 skips the music file at `relative` in the music folder
/// `root`, if it does.
[[nodiscard]] std::optional<SkipReason> skip_reason(std::string_view root,
                                                    std::string_view relative) noexcept;

/// A short description of `reason`, for a `skipped: ` warning.
[[nodiscard]] std::string_view describe(SkipReason reason) noexcept;

/// Walks the music folder `root`, an absolute path: lists it and its
/// subfolders through descriptors, without following symbolic links to
/// folders, prunes every name starting with '.', and takes the status of
/// each music file (requirement 6) whose name isn't skipped. A music file
/// or subfolder that disappears while it's walked is simply not found.
[[nodiscard]] std::expected<FolderWalk, WalkFailure> walk_folder(const std::filesystem::path& root);

} // namespace ks::library::detail
