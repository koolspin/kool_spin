// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// The analysis cache (ADR 0004 §6, specs/analysis-storage/spec.md
/// requirements 5 to 9 and 26): a file for each track, outside the database,
/// holding its beats and its waveform. The cache can always be made again:
/// a file that's missing, or doesn't match the track's analysis, means
/// analyzing the track again.

#include <ks/ipc/analysis_segment.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ks::library {

/// The folder in the cache folder that holds the cache files
/// (requirement 6).
inline constexpr std::string_view kCacheFilesFolderName = "analysis";

/// A cache file's extension.
inline constexpr std::string_view kCacheFileExtension = ".ksan";

/// A cache file's first four bytes (requirement 7).
inline constexpr std::array<char, 4> kCacheMagic{'K', 'S', 'A', 'N'};

/// The layout's version, which a cache file records after its magic.
inline constexpr std::uint32_t kCacheLayoutVersion = 1;

/// The size of a cache file's header: the beats start here.
inline constexpr std::size_t kCacheHeaderSize = 72;

/// The cache folder for these values, each of which may be missing; one that
/// isn't an absolute path counts as missing (requirement 5).
/// - Linux: `<xdg_cache_home>/kool_spin`, or else `<home>/.cache/kool_spin`,
///   or else the same under `account_home`.
/// - macOS: `<home>/Library/Caches/kool_spin`, or else the same under
///   `account_home`.
///
/// Nothing if all that it could use are missing.
[[nodiscard]] std::optional<std::filesystem::path>
cache_directory_path(std::optional<std::string_view> home,
                     std::optional<std::string_view> xdg_cache_home,
                     std::optional<std::string_view> account_home);

/// cache_directory_path() for `HOME`, `XDG_CACHE_HOME`, and the effective
/// user's home directory in the user database, which it reads only if it's
/// needed.
[[nodiscard]] std::optional<std::filesystem::path> default_cache_directory_path();

/// Creates the cache folder `folder` and its missing parents, each with mode
/// 0700, and applies the state folder's rules to it (requirement 5), as
/// ks::ipc::open_state_directory() does. `named` says whether `--cache-dir`
/// named it. Why not, in one line without a prefix, naming `--cache-dir`.
[[nodiscard]] std::expected<void, std::string>
prepare_cache_folder(const std::filesystem::path& folder, bool named);

/// What a cache file's header says (requirement 7), and what a check expects
/// it to say (requirement 9).
struct CacheHeader {
    /// The track's hash, as `tracks.hash` holds it: `hash_high` then
    /// `hash_low`, each big-endian.
    std::array<std::uint8_t, 16> hash{};
    std::uint32_t hash_version = 0;
    std::uint32_t beats_version = 0;
    std::uint32_t waveform_version = 0;
    std::uint32_t sample_rate = 0;
    /// The frames decoded.
    std::uint64_t frames = 0;
    /// How many beats follow the header.
    std::uint64_t beats = 0;
    /// How many waveform points follow the beats.
    std::uint64_t points = 0;

    friend bool operator==(const CacheHeader&, const CacheHeader&) = default;
};

/// A whole cache file: its header's values, with the beats and the points
/// in place of their counts.
struct CacheContents {
    std::array<std::uint8_t, 16> hash{};
    std::uint32_t hash_version = 0;
    std::uint32_t beats_version = 0;
    std::uint32_t waveform_version = 0;
    std::uint32_t sample_rate = 0;
    std::uint64_t frames = 0;
    /// In frames, strictly increasing, each below `frames`.
    std::vector<std::uint64_t> beats;
    /// ipc::waveform_points() of `frames` at `sample_rate`'s
    /// frames per point.
    std::vector<ipc::WaveformPoint> points;

    friend bool operator==(const CacheContents&, const CacheContents&) = default;
};

/// The header that `contents` is written with.
[[nodiscard]] CacheHeader header_of(const CacheContents& contents) noexcept;

/// The cache file of the track with `hash` and `hash_version`, in the cache
/// folder `folder` (requirement 6):
/// `<folder>/analysis/<hh>/<32 hex digits>-<hash_version>.ksan`.
[[nodiscard]] std::filesystem::path cache_file_path(const std::filesystem::path& folder,
                                                    const std::array<std::uint8_t, 16>& hash,
                                                    std::uint32_t hash_version);

/// Writes `contents` as its track's cache file in `folder` (requirement 8):
/// to `<name>.tmp`, synced, then renamed over `<name>`, making its folders as
/// it must. Why not, in one line without a prefix.
[[nodiscard]] std::expected<void, std::string> write_cache_file(const std::filesystem::path& folder,
                                                                const CacheContents& contents);

/// Whether the cache file of `expected`'s track in `folder` matches
/// `expected` (requirement 9): reads only its header and its status. Why
/// not, in one line without a prefix.
[[nodiscard]] std::expected<void, std::string> check_cache_file(const std::filesystem::path& folder,
                                                                const CacheHeader& expected);

/// Reads the cache file of `expected`'s track in `folder`, if it matches
/// `expected`, and its beats increase strictly and are each below `frames`
/// (requirement 9). Why not, in one line without a prefix.
[[nodiscard]] std::expected<CacheContents, std::string>
read_cache_file(const std::filesystem::path& folder, const CacheHeader& expected);

} // namespace ks::library
