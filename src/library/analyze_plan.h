// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// Private to ks::library: working out what an analyze() run covers, which
/// tracks need analyzing (specs/analysis-storage/spec.md requirements 10, 11,
/// and 24), and which file to ask for (requirement 12). plan_analysis() reads
/// the database and the cache files' headers, and opens the music folders to
/// see whether they're online, never a music file; choose_file() opens a
/// track's music files.

#include <ks/ipc/fd.h>
#include <ks/library/analysis_cache.h>
#include <ks/library/analyze.h>

#include "walk.h"
#include <SQLiteCpp/Database.h>

#include <array>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace ks::library::detail {

/// A music folder that the run covers.
struct CoveredFolder {
    std::int64_t id = 0;
    std::string path;
    /// Why it's offline (requirement 10), if it is: the error's text.
    std::optional<std::string> offline;
};

/// One of a track's candidates: a present file in a covered, online folder.
struct AnalysisCandidate {
    /// The music folder's path and the file's, joined.
    std::string full_path;
    /// The status in its row, as the scan stored it.
    FileStatus status;
};

/// What a track already has in `analyses`.
struct KnownAnalysis {
    AnalyzerVersions versions;
    /// A result's cache-file header, as check_cache_file() expects it; nothing
    /// for a refusal.
    std::optional<CacheHeader> result;
};

/// A track with candidates.
struct PlannedTrack {
    std::int64_t id = 0;
    std::array<std::uint8_t, 16> hash{};
    std::uint32_t hash_version = 0;
    /// In the order of their music folders' paths, then their own, by bytes.
    std::vector<AnalysisCandidate> candidates;
    std::optional<KnownAnalysis> analysis;
    /// Requirement 11.
    bool needs_analyzing = false;
};

/// What a run covers.
struct AnalysisPlan {
    /// Sorted by path, each once.
    std::vector<CoveredFolder> folders;
    /// Every track with candidates, in the order of their first candidates.
    std::vector<PlannedTrack> tracks;
};

/// Works out what a run covers: the music folders `named` names (all, if
/// it's empty; each once), whether each is online, and each track with
/// candidates in the online ones, with whether it needs analyzing, given
/// `all` (`--all`), the cache folder, and the run's versions. NotFound for a
/// named folder that isn't in the library. Throws SQLite's exceptions.
[[nodiscard]] std::expected<AnalysisPlan, AnalyzeFailure>
plan_analysis(SQLite::Database& db, const std::vector<std::filesystem::path>& named,
              const std::filesystem::path& cache_folder, bool all,
              const AnalyzerVersions& versions);

/// The file chosen to ask for a track's analysis (requirement 12).
struct ChosenFile {
    /// Open read-only: a regular file whose status is its row's.
    ipc::Fd file;
    /// Its full path.
    std::string path;
};

/// Why no file was chosen.
enum class NotChosenReason : std::uint8_t {
    /// Some candidate's status wasn't its row's.
    Changed,
    /// No candidate could be opened as a regular file, and none had changed.
    Unavailable,
};

/// No file was chosen (requirement 12).
struct NotChosen {
    NotChosenReason reason = NotChosenReason::Unavailable;
    /// For Changed, the full path of the first candidate that changed; for
    /// Unavailable, the last candidate's.
    std::string path;
    /// For Unavailable, the last candidate's reason; empty for Changed.
    std::string why;
};

/// Takes `track`'s candidates in order and opens the first that can be
/// opened (read-only, with O_NONBLOCK and O_NOCTTY), is a regular file, and
/// whose fstat() status is its row's (requirement 12).
[[nodiscard]] std::expected<ChosenFile, NotChosen> choose_file(const PlannedTrack& track);

} // namespace ks::library::detail
