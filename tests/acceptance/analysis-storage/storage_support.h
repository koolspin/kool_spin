// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Helpers for the acceptance tests of specs/analysis-storage/spec.md: a
// library filled by a scan with the scanner's fake reader, analyzed with the
// fake analyst (fake_analyst.h), and what it holds afterwards, in the
// database and in the cache. Built on the scanner tests' helpers
// (scanner_support.h), and through them the library-core tests'.

#include <ks/library/analyses.h>
#include <ks/library/analysis_cache.h>
#include <ks/library/analyze.h>
#include <ks/library/database.h>
#include <ks/library/files.h>

#include "fake_analyst.h"
#include "scanner_support.h"
#include <SQLiteCpp/SQLiteCpp.h>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <format>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ks::analysis_storage::test {

namespace fs = std::filesystem;
using namespace std::chrono_literals;
using library_core::test::at;
using library_core::test::kT0;
using scanner::test::eventually;
using scanner::test::kT1;
using scanner::test::Library;
using scanner::test::tagged;
using scanner::test::write_script;

/// Analysis runs' start times: a day apart, after the scanner's.
inline constexpr std::chrono::sys_seconds kA1 = scanner::test::kT4 + std::chrono::days{1};
inline constexpr std::chrono::sys_seconds kA2 = kA1 + std::chrono::days{1};
inline constexpr std::chrono::sys_seconds kA3 = kA2 + std::chrono::days{1};
inline constexpr std::chrono::sys_seconds kA4 = kA3 + std::chrono::days{1};
inline constexpr std::chrono::sys_seconds kA5 = kA4 + std::chrono::days{1};

/// The helper program that killed_test.cpp runs.
inline constexpr std::string_view kStorageHelperPath = KS_STORAGE_HELPER_PATH;

/// A library in a temporary directory, with music folders and a cache
/// folder beside it, the fake reader to scan with, and the fake analyst to
/// analyze with.
class Storage : public Library {
public:
    Storage() : analyst_{std::make_shared<FakeAnalystState>()} {}

    [[nodiscard]] fs::path cache() const { return dir() / "cache"; }
    [[nodiscard]] FakeAnalystState& analyst() noexcept { return *analyst_; }
    [[nodiscard]] std::shared_ptr<FakeAnalystState> analyst_state() const { return analyst_; }

    /// Options for a run that starts at `start`, with short waits before
    /// asking again.
    [[nodiscard]] static library::AnalyzeOptions analyze_options(std::chrono::sys_seconds start) {
        library::AnalyzeOptions options;
        options.start = at(start);
        options.first_retry = 100ms;
        options.second_retry = 200ms;
        return options;
    }

    /// Analyzes with `options` and `connect`, the fake analyst answering
    /// with the run's versions, and returns what it did.
    library::AnalyzeReport analyze_with(const library::AnalyzeOptions& options,
                                        const library::ConnectAnalyst& connect) {
        const std::expected<void, std::string> prepared =
            library::prepare_cache_folder(cache(), true);
        CAPTURE(prepared ? std::string{} : prepared.error());
        REQUIRE(prepared.has_value());
        analyst_->answer_with(options.versions);
        std::expected<library::Database, library::OpenFailure> db =
            writer(std::chrono::time_point_cast<std::chrono::seconds>(options.start));
        std::expected<library::AnalyzeReport, library::AnalyzeFailure> report =
            library::analyze(*db, cache(), options, connect);
        CAPTURE(report ? std::string{} : report.error().message);
        REQUIRE(report.has_value());
        return std::move(*report);
    }

    /// Analyzes with `options` and the fake analyst.
    library::AnalyzeReport analyze(const library::AnalyzeOptions& options) {
        return analyze_with(options, fake_connect(analyst_));
    }

    /// Analyzes every music folder, starting at `start`.
    library::AnalyzeReport analyze(std::chrono::sys_seconds start) {
        return analyze(analyze_options(start));
    }

    /// Every analysis, by track.
    [[nodiscard]] std::vector<library::StoredAnalysis> analyses() const {
        const std::expected<library::Database, library::OpenFailure> db =
            library::open_reader(library(), true, at(kT0));
        REQUIRE(db.has_value());
        std::expected<std::vector<library::StoredAnalysis>, std::string> all =
            library::list_analyses(*db);
        CAPTURE(all ? std::string{} : all.error());
        REQUIRE(all.has_value());
        return std::move(*all);
    }

private:
    std::shared_ptr<FakeAnalystState> analyst_;
};

/// The analysis of the track with `id`, if there's one.
inline std::optional<library::StoredAnalysis>
find_analysis(const std::vector<library::StoredAnalysis>& all, std::int64_t id) {
    const auto found = std::ranges::find_if(
        all, [&](const library::StoredAnalysis& one) { return one.track_id == id; });
    if (found == all.end()) {
        return std::nullopt;
    }
    return *found;
}

/// The analysis of the track of the file at `path` in `folder`, if its track
/// has one.
inline std::optional<library::StoredAnalysis>
analysis_of(const Storage& storage, const fs::path& folder, std::string_view path) {
    const library::Track track = scanner::test::track_of(storage.listing(), folder, path);
    return find_analysis(storage.analyses(), track.id);
}

/// The track of the file at `path` in `folder`.
inline library::Track track_at(const Storage& storage, const fs::path& folder,
                               std::string_view path) {
    return scanner::test::track_of(storage.listing(), folder, path);
}

/// The result requirement 2 stores for `found`, for the track `id`, by a
/// run with `versions` that started at `start`.
inline library::StoredAnalysis result_of(std::int64_t id, const library::AnalyzedFile& found,
                                         const library::AnalyzerVersions& versions,
                                         std::chrono::sys_seconds start) {
    const ipc::msg::Analysis& s = found.summary;
    return library::StoredAnalysis{
        .track_id = id,
        .beats_version = versions.beats,
        .loudness_version = versions.loudness,
        .waveform_version = versions.waveform,
        .analyzed_at = start,
        .refused = std::nullopt,
        .sample_rate = s.sample_rate,
        .frames = s.frames,
        .bpm = s.has_grid ? std::optional<double>{s.bpm} : std::nullopt,
        .first_beat = s.has_grid ? std::optional<double>{s.first_beat} : std::nullopt,
        .beats = s.beats,
        .integrated = s.has_integrated ? std::optional<double>{s.integrated} : std::nullopt,
        .loudness_range = s.range,
        .true_peak = s.has_true_peak ? std::optional<double>{s.true_peak} : std::nullopt,
        .points = s.points,
    };
}

/// The refusal requirement 2 stores, with `text`.
inline library::StoredAnalysis refusal_of(std::int64_t id, const std::string& text,
                                          const library::AnalyzerVersions& versions,
                                          std::chrono::sys_seconds start) {
    return library::StoredAnalysis{.track_id = id,
                                   .beats_version = versions.beats,
                                   .loudness_version = versions.loudness,
                                   .waveform_version = versions.waveform,
                                   .analyzed_at = start,
                                   .refused = text,
                                   .sample_rate = std::nullopt,
                                   .frames = std::nullopt,
                                   .bpm = std::nullopt,
                                   .first_beat = std::nullopt,
                                   .beats = std::nullopt,
                                   .integrated = std::nullopt,
                                   .loudness_range = std::nullopt,
                                   .true_peak = std::nullopt,
                                   .points = std::nullopt};
}

/// What the fake gives the file whose script is `script` and whose sidecar
/// is `sidecar`, with `versions`.
inline library::AnalyzedFile fake_of(const Script& script, const Sidecar& sidecar = {},
                                     const library::AnalyzerVersions& versions = {}) {
    return fake_analysis(script, sidecar, versions);
}

/// The cache file's contents that requirement 13 writes for `found`, of
/// `track`, by a run with `versions`.
inline library::CacheContents contents_of(const library::Track& track,
                                          const library::AnalyzedFile& found,
                                          const library::AnalyzerVersions& versions = {}) {
    return library::CacheContents{.hash = track.hash,
                                  .hash_version = track.hash_version,
                                  .beats_version = versions.beats,
                                  .waveform_version = versions.waveform,
                                  .sample_rate = found.summary.sample_rate,
                                  .frames = found.summary.frames,
                                  .beats = found.analysis.beats,
                                  .points = found.analysis.waveform.points};
}

/// The header a cache file must have to match `stored`, of `track`
/// (requirement 9).
inline library::CacheHeader header_for(const library::Track& track,
                                       const library::StoredAnalysis& stored) {
    return library::CacheHeader{.hash = track.hash,
                                .hash_version = track.hash_version,
                                .beats_version = stored.beats_version,
                                .waveform_version = stored.waveform_version,
                                .sample_rate = stored.sample_rate.value_or(0),
                                .frames = stored.frames.value_or(0),
                                .beats = stored.beats.value_or(0),
                                .points = stored.points.value_or(0)};
}

/// The cache file of `track` in `storage`'s cache.
inline fs::path cache_file_of(const Storage& storage, const library::Track& track) {
    return library::cache_file_path(storage.cache(), track.hash, track.hash_version);
}

/// True if every result in `storage` has a cache file that matches it.
inline bool every_result_cached(const Storage& storage) {
    const library::Listing listing = storage.listing();
    return std::ranges::all_of(storage.analyses(), [&](const library::StoredAnalysis& stored) {
        if (stored.refused) {
            return true;
        }
        const library::Track track = scanner::test::track_with(listing, stored.track_id);
        const std::expected<void, std::string> check =
            library::check_cache_file(storage.cache(), header_for(track, stored));
        if (!check) {
            UNSCOPED_INFO("track " << stored.track_id << ": " << check.error());
        }
        return check.has_value();
    });
}

/// The counts, written out: tracks, then analyzed, refused, unavailable,
/// changed, and unchanged.
inline library::AnalyzeCounts counts(std::size_t tracks, std::size_t analyzed, std::size_t refused,
                                     std::size_t unavailable, std::size_t changed,
                                     std::size_t unchanged) {
    return library::AnalyzeCounts{.tracks = tracks,
                                  .analyzed = analyzed,
                                  .refused = refused,
                                  .unavailable = unavailable,
                                  .changed = changed,
                                  .unchanged = unchanged};
}

/// The line requirement 22 prints for `c`.
inline std::string line_for(const library::AnalyzeCounts& c) {
    return std::format("{} tracks: {} analyzed, {} refused, {} unavailable, {} changed, "
                       "{} unchanged",
                       c.tracks, c.analyzed, c.refused, c.unavailable, c.changed, c.unchanged);
}

/// How many analyses a separate, read-only connection sees.
inline std::int64_t analyses_seen(const fs::path& database) {
    SQLite::Database db{database.string(), SQLite::OPEN_READONLY};
    return db.execAndGet("SELECT count(*) FROM analyses").getInt64();
}

} // namespace ks::analysis_storage::test
