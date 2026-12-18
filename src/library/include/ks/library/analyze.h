// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// Analyzing the library (ADR 0004 §8, specs/analysis-storage/spec.md):
/// picking the tracks that need it, having one file of each analyzed, and
/// storing the results, in the database and the cache. Nothing here prints
/// anything, or links ks::client: the analyst is given to analyze(), so tests
/// can give it one of their own.

#include <ks/analysis/results.h>
#include <ks/analysis/versions.h>
#include <ks/ipc/messages.h>
#include <ks/library/database.h>
#include <ks/library/scan.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace ks::library {

/// What a worker found: the summary it sent, and what was copied out of its
/// analysis segment and checked by ks::client::read_analysis().
struct AnalyzedFile {
    ipc::msg::Analysis summary;
    analysis::Analysis analysis;
};

/// The answer to an Analyst::start_analysis() (requirement 25): what a worker
/// found, or why not: Error Refused (including a segment that
/// read_analysis() refused, as `invalid analysis: <why>`), Error Unavailable,
/// or Error NotSupported.
struct AnalysisAnswer {
    /// What start_analysis() returned.
    std::uint32_t request_id = 0;
    std::expected<AnalyzedFile, ipc::msg::Error> result;
};

/// Has files analyzed (requirement 25): shaped as ks::client::Session's
/// start_analysis() and next_analysis(), with the scan's ReaderFailure for
/// its failures. ks-library gives analyze() one that wraps a Session, and
/// decides there when kool_spin has stopped answering, as `ks-library read`
/// does; tests give it their own.
class Analyst {
public:
    Analyst() = default;
    Analyst(const Analyst&) = delete;
    Analyst& operator=(const Analyst&) = delete;
    Analyst(Analyst&&) = delete;
    Analyst& operator=(Analyst&&) = delete;
    virtual ~Analyst() = default;

    /// Asks for the file open read-only as `file` to be analyzed, and returns
    /// its request ID without waiting for the answer. The caller may close
    /// `file` once this returns.
    [[nodiscard]] virtual std::expected<std::uint32_t, ReaderFailure> start_analysis(int file) = 0;

    /// The next answer to any start_analysis(), in the order they come, which
    /// may not be the order they were asked for. ReaderError means what it
    /// means for Reader::next_read().
    [[nodiscard]] virtual std::expected<AnalysisAnswer, ReaderFailure>
    next_analysis(std::chrono::milliseconds timeout) = 0;
};

/// Called once, when the first track is about to be asked for
/// (requirement 20): an analyst, or why there's none, in one line without a
/// prefix.
using ConnectAnalyst = std::function<std::expected<std::unique_ptr<Analyst>, std::string>()>;

/// The three analyzers' versions.
struct AnalyzerVersions {
    std::uint32_t beats = analysis::kBeatsVersion;
    std::uint32_t loudness = analysis::kLoudnessVersion;
    std::uint32_t waveform = analysis::kWaveformVersion;

    friend bool operator==(const AnalyzerVersions&, const AnalyzerVersions&) = default;
};

/// How a run goes (requirement 25).
struct AnalyzeOptions {
    /// The music folders to cover, found as remove_music_folder() finds one;
    /// each must be absolute. Empty: every music folder.
    std::vector<std::filesystem::path> folders;
    /// `--all`: analyze every track with candidates, whatever it has.
    bool all = false;
    /// The run's start, from the writer's clock: stored, in whole seconds, as
    /// `analyzed_at`.
    std::chrono::system_clock::time_point start = std::chrono::system_clock::now();
    /// The run's versions (requirement 30): stored with each analysis, and
    /// compared with those stored.
    AnalyzerVersions versions;
    /// How long after an Unavailable answer a track is asked for again, the
    /// first time and the second (requirement 17).
    std::chrono::milliseconds first_retry{1'000};
    std::chrono::milliseconds second_retry{5'000};
    /// The most tracks in one transaction, and the longest a transaction
    /// waits for more before it's committed (requirement 18).
    std::size_t batch_tracks = 500;
    std::chrono::milliseconds batch_time{2'000};
    /// How often a progress line is given while tracks are being analyzed
    /// (requirement 22).
    std::chrono::milliseconds progress_every{10'000};
    /// Given each line of requirement 22 for standard error, as it happens,
    /// without the `ks-library: ` prefix. May be empty.
    std::function<void(std::string_view)> on_message;
    /// Called after each batch commits, with how many tracks it wrote. May be
    /// empty.
    std::function<void(std::size_t)> on_commit;
};

/// What a run did with the tracks it covered (requirement 22).
struct AnalyzeCounts {
    /// Tracks with candidates: the sum of the five that follow.
    std::size_t tracks = 0;
    std::size_t analyzed = 0;
    std::size_t refused = 0;
    std::size_t unavailable = 0;
    std::size_t changed = 0;
    std::size_t unchanged = 0;

    friend bool operator==(const AnalyzeCounts&, const AnalyzeCounts&) = default;
};

/// What a run did.
struct AnalyzeReport {
    AnalyzeCounts counts;
    /// Every line given to AnalyzeOptions::on_message, in order.
    std::vector<std::string> messages;
    /// Requirement 23: no music folder was offline, and every track that
    /// needed analyzing was analyzed or refused.
    bool whole = false;
};

/// Why a run couldn't start, or stopped.
enum class AnalyzeError : std::uint8_t {
    /// A folder in AnalyzeOptions::folders isn't in the library. Nothing was
    /// analyzed.
    NotFound,
    /// The database was opened by open_reader().
    ReadOnly,
    /// An error from SQLite: what was committed stays (requirement 28).
    Database,
};

struct AnalyzeFailure {
    AnalyzeError error = AnalyzeError::Database;
    /// One line, without a prefix.
    std::string message;
};

/// Analyzes the tracks that need it (requirements 10 to 20), with the cache
/// in `cache_folder`, which prepare_cache_folder() accepted, through the
/// analyst that `connect` gives, if any track needs analyzing.
[[nodiscard]] std::expected<AnalyzeReport, AnalyzeFailure>
analyze(Database& database, const std::filesystem::path& cache_folder,
        const AnalyzeOptions& options, const ConnectAnalyst& connect);

/// The line on standard output (requirement 22), without its newline:
/// `<n> tracks: <n> analyzed, <n> refused, <n> unavailable, <n> changed,
/// <n> unchanged`.
[[nodiscard]] std::string describe(const AnalyzeCounts& counts);

} // namespace ks::library
