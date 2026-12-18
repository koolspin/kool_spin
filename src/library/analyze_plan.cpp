// SPDX-License-Identifier: GPL-3.0-or-later
// Which tracks an analyze() run covers, which need analyzing, and which file
// to ask for (specs/analysis-storage/spec.md requirements 10, 11, 12, and 24).

#include "analyze_plan.h"

#include <ks/library/analysis_cache.h>
#include <ks/library/analyze.h>

#include "lookup.h"
#include "walk.h"
#include <SQLiteCpp/Column.h>
#include <SQLiteCpp/Database.h>
#include <SQLiteCpp/Statement.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <filesystem>
#include <format>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace ks::library::detail {

namespace {

namespace fs = std::filesystem;

std::string error_text(int error) {
    return std::error_code{error, std::system_category()}.message();
}

/// `relative`, a path in the music folder `root`, as a full path, as the
/// scan joins them.
std::string joined(std::string_view root, std::string_view relative) {
    std::string full{root};
    if (!full.ends_with('/')) {
        full += '/';
    }
    full += relative;
    return full;
}

/// Every music folder, sorted by the bytes of its path.
std::vector<CoveredFolder> all_folders(SQLite::Database& db) {
    std::vector<CoveredFolder> folders;
    SQLite::Statement query{db, "SELECT id, path FROM music_folders"};
    while (query.executeStep()) {
        folders.push_back({.id = query.getColumn(0).getInt64(),
                           .path = query.getColumn(1).getString(),
                           .offline = std::nullopt});
    }
    std::ranges::sort(folders, {}, &CoveredFolder::path);
    return folders;
}

/// The music folders that `named` names (all, if it's empty), each once,
/// sorted by path, found as the scan finds them; or the first that isn't in
/// the library.
std::expected<std::vector<CoveredFolder>, AnalyzeFailure>
chosen(std::vector<CoveredFolder> all, const std::vector<fs::path>& named) {
    if (named.empty()) {
        return all;
    }
    std::vector<bool> wanted(all.size(), false);
    for (const fs::path& path : named) {
        bool found = false;
        for (const std::string& candidate : folder_candidates(path)) {
            const auto at = std::ranges::find(all, candidate, &CoveredFolder::path);
            if (at != all.end()) {
                wanted.at(static_cast<std::size_t>(at - all.begin())) = true;
                found = true;
                break;
            }
        }
        if (!found) {
            return std::unexpected{
                AnalyzeFailure{.error = AnalyzeError::NotFound,
                               .message = std::format("{} isn't a music folder in the library",
                                                      printable(path.string()))}};
        }
    }
    std::vector<CoveredFolder> folders;
    for (std::size_t i = 0; i < all.size(); ++i) {
        if (wanted.at(i)) {
            folders.push_back(std::move(all.at(i)));
        }
    }
    return folders;
}

/// Why `path` can't be opened as a folder, if it can't (requirement 10).
std::optional<std::string> offline_reason(const std::string& path) {
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg): open() is variadic
    const int fd = ::open(path.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0) {
        return error_text(errno);
    }
    ::close(fd);
    return std::nullopt;
}

/// One row of the query: a present file in a covered, online folder, with
/// its track and the track's analysis.
struct CandidateRow {
    std::size_t folder = 0;
    std::string path;
    FileStatus status;
    std::int64_t track_id = 0;
    std::array<std::uint8_t, 16> hash{};
    std::uint32_t hash_version = 0;
    std::optional<KnownAnalysis> analysis;
};

std::uint32_t u32(const SQLite::Column& column) {
    return static_cast<std::uint32_t>(column.getInt64());
}

std::uint64_t u64(const SQLite::Column& column) {
    return static_cast<std::uint64_t>(column.getInt64());
}

/// Every present file in `folders`' online ones, with its track and its
/// analysis, in one query, sorted by folder path, then by path.
std::vector<CandidateRow> candidate_rows(SQLite::Database& db,
                                         const std::vector<CoveredFolder>& folders) {
    std::map<std::int64_t, std::size_t> online;
    for (std::size_t i = 0; i < folders.size(); ++i) {
        if (!folders.at(i).offline) {
            online.emplace(folders.at(i).id, i);
        }
    }
    std::vector<CandidateRow> rows;
    if (online.empty()) {
        return rows;
    }
    SQLite::Statement query{
        db, "SELECT f.folder_id, f.path, f.size, f.mtime_ns, f.ctime_ns, t.id, t.hash, "
            "t.hash_version, a.track_id IS NOT NULL, a.beats_version, a.loudness_version, "
            "a.waveform_version, a.refused IS NOT NULL, a.sample_rate, a.frames, a.beats, a.points "
            "FROM files AS f JOIN tracks AS t ON t.id = f.track_id "
            "LEFT JOIN analyses AS a ON a.track_id = t.id "
            "WHERE f.missing_since IS NULL"};
    while (query.executeStep()) {
        const auto folder = online.find(query.getColumn(0).getInt64());
        if (folder == online.end()) {
            continue;
        }
        CandidateRow row{.folder = folder->second,
                         .path = query.getColumn(1).getString(),
                         .status = {.size = query.getColumn(2).getInt64(),
                                    .mtime_ns = query.getColumn(3).getInt64(),
                                    .ctime_ns = query.getColumn(4).getInt64()},
                         .track_id = query.getColumn(5).getInt64(),
                         .hash = {},
                         .hash_version = u32(query.getColumn(7)),
                         .analysis = std::nullopt};
        const SQLite::Column hash = query.getColumn(6);
        if (hash.getBytes() == static_cast<int>(row.hash.size())) {
            std::memcpy(row.hash.data(), hash.getBlob(), row.hash.size());
        }
        if (query.getColumn(8).getInt() != 0) {
            KnownAnalysis known{.versions = {.beats = u32(query.getColumn(9)),
                                             .loudness = u32(query.getColumn(10)),
                                             .waveform = u32(query.getColumn(11))},
                                .result = std::nullopt};
            if (query.getColumn(12).getInt() == 0) {
                known.result = CacheHeader{.hash = row.hash,
                                           .hash_version = row.hash_version,
                                           .beats_version = known.versions.beats,
                                           .waveform_version = known.versions.waveform,
                                           .sample_rate = u32(query.getColumn(13)),
                                           .frames = u64(query.getColumn(14)),
                                           .beats = u64(query.getColumn(15)),
                                           .points = u64(query.getColumn(16))};
            }
            row.analysis = known;
        }
        rows.push_back(std::move(row));
    }
    std::ranges::sort(rows, [&folders](const CandidateRow& a, const CandidateRow& b) {
        const std::string& a_folder = folders.at(a.folder).path;
        const std::string& b_folder = folders.at(b.folder).path;
        if (a_folder != b_folder) {
            return a_folder < b_folder;
        }
        return a.path < b.path;
    });
    return rows;
}

/// Requirement 11, for a track with candidates.
bool needs_analyzing(const PlannedTrack& track, const fs::path& cache_folder, bool all,
                     const AnalyzerVersions& versions) {
    if (all || !track.analysis || track.analysis->versions != versions) {
        return true;
    }
    return track.analysis->result && !check_cache_file(cache_folder, *track.analysis->result);
}

} // namespace

std::expected<AnalysisPlan, AnalyzeFailure> plan_analysis(SQLite::Database& db,
                                                          const std::vector<fs::path>& named,
                                                          const fs::path& cache_folder, bool all,
                                                          const AnalyzerVersions& versions) {
    auto folders = chosen(all_folders(db), named);
    if (!folders) {
        return std::unexpected{std::move(folders.error())};
    }
    AnalysisPlan plan;
    plan.folders = std::move(*folders);
    for (CoveredFolder& folder : plan.folders) {
        folder.offline = offline_reason(folder.path);
    }
    std::map<std::int64_t, std::size_t> track_index;
    for (const CandidateRow& row : candidate_rows(db, plan.folders)) {
        const auto [at, added] = track_index.try_emplace(row.track_id, plan.tracks.size());
        if (added) {
            plan.tracks.push_back({.id = row.track_id,
                                   .hash = row.hash,
                                   .hash_version = row.hash_version,
                                   .candidates = {},
                                   .analysis = row.analysis,
                                   .needs_analyzing = false});
        }
        plan.tracks.at(at->second)
            .candidates.push_back({.full_path = joined(plan.folders.at(row.folder).path, row.path),
                                   .status = row.status});
    }
    for (PlannedTrack& track : plan.tracks) {
        track.needs_analyzing = needs_analyzing(track, cache_folder, all, versions);
    }
    return plan;
}

std::expected<ChosenFile, NotChosen> choose_file(const PlannedTrack& track) {
    // The first candidate that changed, if one did.
    std::optional<std::string> changed;
    std::string why = "it has no files";
    std::string last;
    for (const AnalysisCandidate& candidate : track.candidates) {
        last = candidate.full_path;
        int fd = -1;
        for (;;) {
            // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg): open() is variadic
            fd = ::open(last.c_str(), O_RDONLY | O_NONBLOCK | O_NOCTTY | O_CLOEXEC);
            if (fd >= 0 || errno != EINTR) {
                break;
            }
        }
        if (fd < 0) {
            why = error_text(errno);
            continue;
        }
        ipc::Fd file{fd};
        struct stat info{};
        if (::fstat(file.get(), &info) != 0) {
            why = error_text(errno);
            continue;
        }
        if (!S_ISREG(info.st_mode)) {
            why = "it isn't a regular file";
            continue;
        }
        if (status_of(info) != candidate.status) {
            if (!changed) {
                changed = last;
            }
            continue;
        }
        return ChosenFile{.file = std::move(file), .path = last};
    }
    if (changed) {
        return std::unexpected{
            NotChosen{.reason = NotChosenReason::Changed, .path = std::move(*changed), .why = {}}};
    }
    return std::unexpected{NotChosen{
        .reason = NotChosenReason::Unavailable, .path = std::move(last), .why = std::move(why)}};
}

} // namespace ks::library::detail
