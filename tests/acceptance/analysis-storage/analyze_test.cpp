// SPDX-License-Identifier: GPL-3.0-or-later
// Acceptance tests for specs/analysis-storage/spec.md: analyzing with the
// fake analyst (fake_analyst.h), in this process: a first run, a run with
// nothing to do, which tracks need analyzing and from which file, refused
// tracks, answers that aren't stored, unavailable tracks, batches, and scans
// that leave analyses alone (requirements 2 to 4 and 10 to 20).

#include <ks/library/analyze.h>

#include <ks/analysis/versions.h>
#include <ks/library/analyses.h>
#include <ks/library/analysis_cache.h>
#include <ks/library/database.h>
#include <ks/library/files.h>

#include "storage_support.h"
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <format>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {

using namespace ks::analysis_storage::test;
using ks::library_core::test::bytes_of;
using ks::library_core::test::skip_as_root;
using ks::scanner::test::asks_for;
using ks::scanner::test::kT2;
using ks::scanner::test::kT3;
using ks::scanner::test::lines_with;
using ks::scanner::test::rewrite;
namespace library = ks::library;

/// A run on a thread of its own, with the fake analyst, so the test can
/// watch the database and the cache while the fake holds an answer. The fake
/// lets go of its answers when the run is finished or destroyed.
class BackgroundRun {
public:
    BackgroundRun(Storage& storage, library::AnalyzeOptions options) : storage_{&storage} {
        REQUIRE(library::prepare_cache_folder(storage.cache(), true).has_value());
        storage.analyst().answer_with(options.versions);
        thread_ = std::thread{[this, options = std::move(options)] {
            run(options);
            done_ = true;
        }};
    }
    BackgroundRun(const BackgroundRun&) = delete;
    BackgroundRun& operator=(const BackgroundRun&) = delete;
    BackgroundRun(BackgroundRun&&) = delete;
    BackgroundRun& operator=(BackgroundRun&&) = delete;
    ~BackgroundRun() { join(); }

    /// True once the run has ended.
    [[nodiscard]] bool done() const noexcept { return done_; }

    /// Lets the held answers go, waits for the run, and returns its report.
    library::AnalyzeReport finish() {
        join();
        CAPTURE(failure_);
        REQUIRE(report_.has_value());
        return std::move(report_).value_or(library::AnalyzeReport{});
    }

private:
    void run(const library::AnalyzeOptions& options) {
        std::expected<library::Database, library::OpenFailure> db =
            library::open_writer(storage_->library(), true, options.start);
        if (!db) {
            failure_ = db.error().message;
            return;
        }
        std::expected<library::AnalyzeReport, library::AnalyzeFailure> report = library::analyze(
            *db, storage_->cache(), options, fake_connect(storage_->analyst_state()));
        if (report) {
            report_ = std::move(*report);
        } else {
            failure_ = report.error().message;
        }
    }

    void join() {
        storage_->analyst().release();
        if (thread_.joinable()) {
            thread_.join();
        }
    }

    Storage* storage_;
    std::thread thread_;
    std::optional<library::AnalyzeReport> report_;
    std::string failure_;
    std::atomic<bool> done_ = false;
};

/// The script of a file of the audio `audio`.
Script song(const std::string& audio) {
    return tagged(audio, audio);
}

/// Writes a file of the audio `audio` at `path`, with `sidecar` beside it.
void write_song(const fs::path& path, const std::string& audio, const Sidecar& sidecar = {}) {
    write_script(path, song(audio));
    write_sidecar(path, sidecar);
}

/// Every cache file in `cache`, at any depth.
std::vector<fs::path> cache_files(const fs::path& cache) {
    std::vector<fs::path> found;
    std::error_code error;
    if (!fs::is_directory(cache, error)) {
        return found;
    }
    for (const fs::directory_entry& entry : fs::recursive_directory_iterator{cache}) {
        if (entry.is_regular_file() && entry.path().extension() == ".ksan") {
            found.push_back(entry.path());
        }
    }
    std::ranges::sort(found);
    return found;
}

/// This build's versions.
constexpr std::uint32_t kBeats = ks::analysis::kBeatsVersion;
constexpr std::uint32_t kLoudness = ks::analysis::kLoudnessVersion;
constexpr std::uint32_t kWaveform = ks::analysis::kWaveformVersion;

/// The versions with beats, loudness, and waveform as given.
library::AnalyzerVersions versions(std::uint32_t beats, std::uint32_t loudness,
                                   std::uint32_t waveform) {
    return library::AnalyzerVersions{.beats = beats, .loudness = loudness, .waveform = waveform};
}

/// Options for a run at `start` with `run_versions`.
library::AnalyzeOptions with_versions(std::chrono::sys_seconds start,
                                      const library::AnalyzerVersions& run_versions) {
    library::AnalyzeOptions options = Storage::analyze_options(start);
    options.versions = run_versions;
    return options;
}

} // namespace

TEST_CASE("Analysis storage: a first run", "[analysis-storage]") {
    Storage lib;
    const fs::path music = lib.add_folder("music");
    write_song(music / "a.mp3", "audio one");
    write_song(music / "c.ogg", "audio one");
    write_song(music / "sub" / "b.flac", "audio two");
    Script odd = song("audio three");
    odd.rate = 48'000;
    odd.frames = 1'234'567;
    write_script(music / "d.wav", odd);
    const Sidecar bare{.bpm = std::nullopt, .integrated = std::nullopt, .true_peak = std::nullopt};
    write_sidecar(music / "d.wav", bare);
    REQUIRE(lib.scan(kT1).whole);

    std::vector<std::string> lines;
    library::AnalyzeOptions options = Storage::analyze_options(kA1);
    options.on_message = [&lines](std::string_view line) { lines.emplace_back(line); };
    const library::AnalyzeReport report = lib.analyze(options);
    CAPTURE(report.messages);
    CHECK(report.whole);
    CHECK(report.messages.empty());
    CHECK(lines.empty());
    CHECK(report.counts == counts(3, 3, 0, 0, 0, 0));
    CHECK(library::describe(report.counts) ==
          "3 tracks: 3 analyzed, 0 refused, 0 unavailable, 0 changed, 0 unchanged");
    CHECK(lib.analyst().connects() == 1);

    // Each track once, from its first candidate, read-only and non-blocking.
    const std::vector<Ask> asks = lib.analyst().asks();
    CHECK(asks.size() == 3);
    CHECK(asks_for(asks, music / "a.mp3") == 1);
    CHECK(asks_for(asks, music / "c.ogg") == 0);
    CHECK(asks_for(asks, music / "d.wav") == 1);
    CHECK(asks_for(asks, music / "sub" / "b.flac") == 1);
    for (const Ask& ask : asks) {
        CAPTURE(ask.path);
        CHECK(ask.read_only);
        CHECK(ask.nonblocking);
    }

    // What's stored, in the database and the cache.
    const library::Listing listing = lib.listing();
    const std::vector<library::StoredAnalysis> all = lib.analyses();
    CHECK(all.size() == 3);
    for (const auto& [path, script, sidecar] :
         std::vector<std::tuple<std::string, Script, Sidecar>>{
             {"a.mp3", song("audio one"), Sidecar{}},
             {"sub/b.flac", song("audio two"), Sidecar{}},
             {"d.wav", odd, bare}}) {
        CAPTURE(path);
        const library::Track track = ks::scanner::test::track_of(listing, music, path);
        const library::AnalyzedFile found = fake_of(script, sidecar);
        const std::optional<library::StoredAnalysis> found_stored = find_analysis(all, track.id);
        REQUIRE(found_stored.has_value());
        const library::StoredAnalysis stored = found_stored.value_or(library::StoredAnalysis{});
        CHECK(stored == result_of(track.id, found, {}, kA1));
        const std::expected<library::CacheContents, std::string> cached =
            library::read_cache_file(lib.cache(), header_for(track, stored));
        CAPTURE(cached ? std::string{} : cached.error());
        REQUIRE(cached.has_value());
        CHECK(*cached == contents_of(track, found));
    }
    // The track with no grid, loudness, or peak.
    const std::optional<library::StoredAnalysis> found_plain =
        find_analysis(all, ks::scanner::test::track_of(listing, music, "d.wav").id);
    REQUIRE(found_plain.has_value());
    const library::StoredAnalysis plain = found_plain.value_or(library::StoredAnalysis{});
    CHECK_FALSE(plain.bpm.has_value());
    CHECK_FALSE(plain.first_beat.has_value());
    CHECK_FALSE(plain.integrated.has_value());
    CHECK_FALSE(plain.true_peak.has_value());
    CHECK(plain.loudness_range == 6.0);
    CHECK(cache_files(lib.cache()).size() == 3);
}

TEST_CASE("Analysis storage: a run with nothing to do", "[analysis-storage]") {
    skip_as_root();
    Storage lib;
    const fs::path music = lib.add_folder("music");
    for (int i = 0; i < 5; ++i) {
        write_song(music / std::format("f{}.mp3", i), std::format("audio {}", i));
    }
    write_song(music / "refused.mp3", "audio refused", Sidecar{.refuse = "no audio"});
    REQUIRE(lib.scan(kT1).whole);
    const library::AnalyzeReport first = lib.analyze(kA1);
    REQUIRE(first.counts == counts(6, 5, 1, 0, 0, 0));
    const std::vector<library::StoredAnalysis> stored = lib.analyses();

    // --all asks for every track again, the refused one too.
    lib.analyst().clear_asks();
    library::AnalyzeOptions all = Storage::analyze_options(kA2);
    all.all = true;
    const library::AnalyzeReport again = lib.analyze(all);
    CHECK(again.counts == counts(6, 5, 1, 0, 0, 0));
    CHECK(lib.analyst().asks().size() == 6);
    CHECK(lib.analyst().connects() == 2);

    // Unreadable: opening any would fail.
    for (const fs::directory_entry& entry : fs::recursive_directory_iterator{music}) {
        if (entry.is_regular_file()) {
            fs::permissions(entry.path(), fs::perms::none);
        }
    }
    lib.analyst().clear_asks();
    const library::AnalyzeReport nothing = lib.analyze(kA3);
    CAPTURE(nothing.messages);
    CHECK(nothing.whole);
    CHECK(nothing.messages.empty());
    CHECK(nothing.counts == counts(6, 0, 0, 0, 0, 6));
    CHECK(lib.analyst().asks().empty());
    CHECK(lib.analyst().connects() == 2);
    // Nothing changed: the second run's analyses stand.
    const std::vector<library::StoredAnalysis> after = lib.analyses();
    REQUIRE(after.size() == stored.size());
    for (const library::StoredAnalysis& one : after) {
        CHECK(one.analyzed_at == kA2);
    }
}

TEST_CASE("Analysis storage: which tracks need analyzing", "[analysis-storage]") {
    Storage lib;
    const fs::path music = lib.add_folder("music");
    for (int i = 0; i < 5; ++i) {
        write_song(music / std::format("t{}.mp3", i), std::format("audio {}", i));
    }
    REQUIRE(lib.scan(kT1).whole);
    REQUIRE(lib.analyze(kA1).counts == counts(5, 5, 0, 0, 0, 0));
    const library::Listing listing = lib.listing();
    const auto track = [&](int i) {
        return ks::scanner::test::track_of(listing, music, std::format("t{}.mp3", i));
    };

    // One cache file deleted, one truncated, and one another track's.
    fs::remove(cache_file_of(lib, track(0)));
    fs::resize_file(cache_file_of(lib, track(1)), 100);
    fs::copy_file(cache_file_of(lib, track(4)), cache_file_of(lib, track(2)),
                  fs::copy_options::overwrite_existing);
    lib.analyst().clear_asks();
    const library::AnalyzeReport repaired = lib.analyze(kA2);
    CHECK(repaired.whole);
    CHECK(repaired.counts == counts(5, 3, 0, 0, 0, 2));
    std::vector<std::string> expected{(music / "t0.mp3").string(), (music / "t1.mp3").string(),
                                      (music / "t2.mp3").string()};
    CHECK(ks::scanner::test::asked_paths(lib.analyst().asks()) == expected);
    CHECK(every_result_cached(lib));

    // Each analyzer's version raised in turn: every track, each time.
    for (const library::AnalyzerVersions& raised :
         {versions(kBeats + 1, kLoudness, kWaveform),
          versions(kBeats + 1, kLoudness + 1, kWaveform),
          versions(kBeats + 1, kLoudness + 1, kWaveform + 1)}) {
        CAPTURE(raised.beats, raised.loudness, raised.waveform);
        lib.analyst().clear_asks();
        const library::AnalyzeReport report = lib.analyze(with_versions(kA3, raised));
        CHECK(report.whole);
        CHECK(report.counts == counts(5, 5, 0, 0, 0, 0));
        CHECK(lib.analyst().asks().size() == 5);
        for (const library::StoredAnalysis& stored : lib.analyses()) {
            CHECK(stored.beats_version == raised.beats);
            CHECK(stored.loudness_version == raised.loudness);
            CHECK(stored.waveform_version == raised.waveform);
        }
        CHECK(every_result_cached(lib));
        // And then nothing, with the same versions.
        lib.analyst().clear_asks();
        CHECK(lib.analyze(with_versions(kA4, raised)).counts == counts(5, 0, 0, 0, 0, 5));
        CHECK(lib.analyst().asks().empty());
    }
}

TEST_CASE("Analysis storage: which file is analyzed", "[analysis-storage]") {
    Storage lib;
    const fs::path music = lib.add_folder("music");

    SECTION("the first candidate that opens and hasn't changed") {
        skip_as_root();
        write_song(music / "x1.mp3", "audio x");
        write_song(music / "x2.mp3", "audio x");
        write_song(music / "x3.mp3", "audio x");
        write_song(music / "y.mp3", "audio y");
        REQUIRE(lib.scan(kT1).whole);
        // x1 goes missing; x2 can't be opened; y changes after the scan.
        fs::remove(music / "x1.mp3");
        REQUIRE(lib.scan(kT2).whole);
        fs::permissions(music / "x2.mp3", fs::perms::none);
        Script changed = song("audio y");
        changed.pad = "rewritten";
        rewrite(music / "y.mp3", changed);

        const library::AnalyzeReport report = lib.analyze(kA1);
        CAPTURE(report.messages);
        CHECK_FALSE(report.whole);
        CHECK(report.counts == counts(2, 1, 0, 0, 1, 0));
        const std::vector<Ask> asks = lib.analyst().asks();
        CHECK(asks.size() == 1);
        CHECK(asks_for(asks, music / "x3.mp3") == 1);
        CHECK(lines_with(report.messages,
                         {(music / "y.mp3").string(), "changed since the last scan"}) == 1);
        CHECK(analysis_of(lib, music, "x3.mp3").has_value());
        CHECK_FALSE(analysis_of(lib, music, "y.mp3").has_value());
    }

    SECTION("only in the music folders named") {
        const fs::path other = lib.add_folder("other");
        write_song(music / "m.mp3", "audio m");
        write_song(other / "o.mp3", "audio o");
        write_song(other / "both.mp3", "audio both");
        write_song(music / "both.mp3", "audio both");
        REQUIRE(lib.scan(kT1).whole);

        library::AnalyzeOptions options = Storage::analyze_options(kA1);
        options.folders = {music};
        const library::AnalyzeReport first = lib.analyze(options);
        CHECK(first.whole);
        CHECK(first.counts == counts(2, 2, 0, 0, 0, 0));
        CHECK(asks_for(lib.analyst().asks(), music / "both.mp3") == 1);
        CHECK(asks_for(lib.analyst().asks(), other / "both.mp3") == 0);
        CHECK_FALSE(analysis_of(lib, other, "o.mp3").has_value());

        options.start = at(kA2);
        options.folders = {other};
        const library::AnalyzeReport second = lib.analyze(options);
        CHECK(second.whole);
        CHECK(second.counts == counts(2, 1, 0, 0, 0, 1));
        CHECK(analysis_of(lib, other, "o.mp3").has_value());
    }

    SECTION("a music folder that's offline") {
        const fs::path gone = lib.add_folder("gone");
        write_song(music / "here.mp3", "audio here");
        write_song(gone / "there.mp3", "audio there");
        REQUIRE(lib.scan(kT1).whole);
        fs::remove_all(gone);

        const library::AnalyzeReport report = lib.analyze(kA1);
        CAPTURE(report.messages);
        CHECK_FALSE(report.whole);
        CHECK(report.counts == counts(1, 1, 0, 0, 0, 0));
        CHECK(lines_with(report.messages, {gone.string(), "offline: "}) == 1);
        CHECK(asks_for(lib.analyst().asks(), gone / "there.mp3") == 0);
    }
}

TEST_CASE("Analysis storage: refused tracks are flagged", "[analysis-storage]") {
    Storage lib;
    const fs::path music = lib.add_folder("music");
    const fs::path bad = music / "bad.mp3";
    const fs::path good = music / "good.mp3";
    write_song(bad, "audio bad", Sidecar{.refuse = "no audio here"});
    write_song(good, "audio good");
    REQUIRE(lib.scan(kT1).whole);

    const library::AnalyzeReport first = lib.analyze(kA1);
    CAPTURE(first.messages);
    CHECK(first.whole);
    CHECK(first.counts == counts(2, 1, 1, 0, 0, 0));
    CHECK(lines_with(first.messages, {"warning: ", bad.string(), "refused: ", "no audio here"}) ==
          1);
    const library::Track bad_track = track_at(lib, music, "bad.mp3");
    const library::Track good_track = track_at(lib, music, "good.mp3");
    CHECK(analysis_of(lib, music, "bad.mp3") == refusal_of(bad_track.id, "no audio here", {}, kA1));
    CHECK_FALSE(fs::exists(cache_file_of(lib, bad_track)));

    // A track with a result that's refused loses its result.
    write_sidecar(good, Sidecar{.refuse = "gone bad"});
    library::AnalyzeOptions all = Storage::analyze_options(kA2);
    all.all = true;
    const library::AnalyzeReport second = lib.analyze(all);
    CHECK(second.whole);
    CHECK(second.counts == counts(2, 0, 2, 0, 0, 0));
    CHECK(analysis_of(lib, music, "good.mp3") == refusal_of(good_track.id, "gone bad", {}, kA2));

    // Not asked for again, until a version changes; then a result clears the
    // refusal.
    write_sidecar(good, Sidecar{});
    write_sidecar(bad, Sidecar{});
    lib.analyst().clear_asks();
    const library::AnalyzeReport third = lib.analyze(kA3);
    CHECK(third.whole);
    CHECK(third.counts == counts(2, 0, 0, 0, 0, 2));
    CHECK(lib.analyst().asks().empty());

    const library::AnalyzerVersions raised = versions(kBeats, kLoudness + 1, kWaveform);
    const library::AnalyzeReport fourth = lib.analyze(with_versions(kA4, raised));
    CHECK(fourth.whole);
    CHECK(fourth.counts == counts(2, 2, 0, 0, 0, 0));
    CHECK(analysis_of(lib, music, "bad.mp3") ==
          result_of(bad_track.id, fake_of(song("audio bad"), {}, raised), raised, kA4));
    CHECK(every_result_cached(lib));
}

TEST_CASE("Analysis storage: answers that aren't stored", "[analysis-storage]") {
    Storage lib;
    const fs::path music = lib.add_folder("music");

    SECTION("another hash, and other versions") {
        const fs::path moved = music / "moved.mp3";
        const fs::path other = music / "other.mp3";
        const fs::path fine = music / "fine.mp3";
        write_song(moved, "audio moved", Sidecar{.audio = "audio elsewhere"});
        write_song(other, "audio other", Sidecar{.versions = versions(9, 9, 9)});
        write_song(fine, "audio fine");
        REQUIRE(lib.scan(kT1).whole);

        const library::AnalyzeReport report = lib.analyze(kA1);
        CAPTURE(report.messages);
        CHECK_FALSE(report.whole);
        CHECK(report.counts == counts(3, 1, 0, 1, 1, 0));
        CHECK(lines_with(report.messages, {moved.string(), "changed since the last scan"}) == 1);
        CHECK(lines_with(report.messages, {other.string(), "analyzed by versions"}) == 1);
        CHECK_FALSE(analysis_of(lib, music, "moved.mp3").has_value());
        CHECK_FALSE(analysis_of(lib, music, "other.mp3").has_value());
        CHECK(analysis_of(lib, music, "fine.mp3").has_value());
        // Only the one that was stored has a cache file.
        CHECK(cache_files(lib.cache()) ==
              std::vector<fs::path>{cache_file_of(lib, track_at(lib, music, "fine.mp3"))});
    }

    SECTION("a cache that can't be written") {
        skip_as_root();
        const fs::path first = music / "a.mp3";
        const fs::path held = music / "b.mp3";
        write_song(first, "audio a");
        write_song(held, "audio b", Sidecar{.hold = true});
        REQUIRE(lib.scan(kT1).whole);

        BackgroundRun run{lib, Storage::analyze_options(kA1)};
        REQUIRE(eventually([&] { return lib.analyst().holding() == 1 || run.done(); }, 60s));
        REQUIRE(lib.analyst().holding() == 1);
        // The first is answered, and its cache file written; then the cache's
        // folders are made unwritable.
        const fs::path written = cache_file_of(lib, track_at(lib, music, "a.mp3"));
        REQUIRE(eventually([&] { return fs::exists(written); }, 10s));
        for (const fs::directory_entry& entry : fs::recursive_directory_iterator{lib.cache()}) {
            if (entry.is_directory()) {
                fs::permissions(entry.path(), fs::perms::owner_read | fs::perms::owner_exec);
            }
        }
        fs::permissions(lib.cache(), fs::perms::owner_read | fs::perms::owner_exec);
        const library::AnalyzeReport report = run.finish();
        CAPTURE(report.messages);
        CHECK_FALSE(report.whole);
        CHECK(report.counts == counts(2, 1, 0, 1, 0, 0));
        CHECK(lines_with(report.messages, {held.string(), "can't write the analysis: "}) == 1);
        CHECK(analysis_of(lib, music, "a.mp3").has_value());
        CHECK_FALSE(analysis_of(lib, music, "b.mp3").has_value());
    }
}

TEST_CASE("Analysis storage: unavailable tracks", "[analysis-storage]") {
    Storage lib;
    const fs::path music = lib.add_folder("music");
    library::AnalyzeOptions options = Storage::analyze_options(kA1);
    options.first_retry = 300ms;
    options.second_retry = 600ms;

    SECTION("asked again, and left") {
        const fs::path once = music / "once.mp3";
        const fs::path thrice = music / "thrice.mp3";
        const fs::path kept = music / "kept.mp3";
        write_song(once, "audio once", Sidecar{.unavailable = 1});
        write_song(thrice, "audio thrice", Sidecar{.unavailable = 3});
        write_song(kept, "audio kept");
        REQUIRE(lib.scan(kT1).whole);

        const library::AnalyzeReport first = lib.analyze(options);
        CAPTURE(first.messages);
        CHECK_FALSE(first.whole);
        CHECK(first.counts == counts(3, 2, 0, 1, 0, 0));
        CHECK(lines_with(first.messages, {thrice.string(), "unavailable: "}) == 1);
        const std::vector<Ask> asks = lib.analyst().asks();
        CHECK(asks_for(asks, once) == 2);
        CHECK(asks_for(asks, thrice) == 3);
        std::vector<std::chrono::steady_clock::time_point> times;
        for (const Ask& ask : asks) {
            if (ask.path == thrice.string()) {
                times.push_back(ask.when);
            }
        }
        REQUIRE(times.size() == 3);
        CHECK(times[1] - times[0] >= options.first_retry);
        CHECK(times[2] - times[1] >= options.second_retry);
        CHECK(analysis_of(lib, music, "once.mp3").has_value());
        CHECK_FALSE(analysis_of(lib, music, "thrice.mp3").has_value());

        // The next run asks for the one that was left, and stores it.
        lib.analyst().clear_asks();
        options.start = at(kA2);
        const library::AnalyzeReport second = lib.analyze(options);
        CHECK(second.whole);
        CHECK(second.counts == counts(3, 1, 0, 0, 0, 2));
        CHECK(asks_for(lib.analyst().asks(), thrice) == 1);
        CHECK(analysis_of(lib, music, "thrice.mp3").has_value());

        // A track with a result that stays unavailable under --all keeps it.
        const std::optional<library::StoredAnalysis> before = analysis_of(lib, music, "kept.mp3");
        REQUIRE(before.has_value());
        write_sidecar(kept, Sidecar{.unavailable = 3});
        library::AnalyzeOptions all = options;
        all.start = at(kA3);
        all.all = true;
        const library::AnalyzeReport third = lib.analyze(all);
        CAPTURE(third.messages);
        CHECK_FALSE(third.whole);
        CHECK(third.counts == counts(3, 2, 0, 1, 0, 0));
        CHECK(lines_with(third.messages, {kept.string(), "unavailable: "}) == 1);
        CHECK(analysis_of(lib, music, "kept.mp3") == before);
        CHECK(every_result_cached(lib));
    }

    SECTION("NotSupported: nothing more is asked for") {
        constexpr std::size_t kTracks = 40;
        for (std::size_t i = 0; i < kTracks; ++i) {
            write_song(music / std::format("f{:02}.mp3", i), std::format("audio {}", i),
                       Sidecar{.not_supported = i == 2});
        }
        REQUIRE(lib.scan(kT1).whole);
        const library::AnalyzeReport report = lib.analyze(options);
        CHECK_FALSE(report.whole);
        CHECK(report.counts == counts(kTracks, 2, 0, kTracks - 2, 0, 0));
        CHECK(lib.analyses().size() == 2);
        const std::vector<Ask> asks = lib.analyst().asks();
        for (std::size_t i = 0; i < kTracks; ++i) {
            CHECK(asks_for(asks, music / std::format("f{:02}.mp3", i)) <= 1);
        }
        CHECK(asks.size() < kTracks);
    }

    SECTION("a connection that fails") {
        write_song(music / "a.mp3", "audio a");
        write_song(music / "b.mp3", "audio b");
        REQUIRE(lib.scan(kT1).whole);
        const library::AnalyzeReport report =
            lib.analyze_with(options, failing_connect(lib.analyst_state()));
        CAPTURE(report.messages);
        CHECK(lib.analyst().connects() == 1);
        CHECK_FALSE(report.whole);
        CHECK(report.counts == counts(2, 0, 0, 2, 0, 0));
        CHECK(std::ranges::count_if(report.messages, [](const std::string& line) {
                  return line.contains("can't reach kool_spin") && !line.contains("unavailable: ");
              }) == 1);
        CHECK(lib.analyses().empty());
    }
}

TEST_CASE("Analysis storage: written in batches", "[analysis-storage]") {
    Storage lib;
    const fs::path music = lib.add_folder("music");

    SECTION("at most 500 tracks a transaction") {
        constexpr std::size_t kTracks = 1'300;
        for (std::size_t i = 0; i < kTracks; ++i) {
            // The 1,201st asked for, in the order of their paths.
            write_song(music / std::format("f{:04}.mp3", i), std::format("audio {}", i),
                       Sidecar{.hold = i == 1'200});
        }
        REQUIRE(lib.scan(kT1).whole);
        library::AnalyzeOptions options = Storage::analyze_options(kA1);
        // Only the count commits.
        options.batch_time = std::chrono::hours{1};
        BackgroundRun run{lib, options};
        REQUIRE(eventually([&] { return lib.analyst().holding() == 1 || run.done(); }, 60s));
        REQUIRE(lib.analyst().holding() == 1);
        CHECK(eventually([&] { return analyses_seen(lib.database()) >= 1'000; }, 10s));
        CHECK(lib.analyst().holding() == 1);
        // Each analysis seen has its cache file.
        CHECK(every_result_cached(lib));
        const library::AnalyzeReport report = run.finish();
        CHECK(report.whole);
        CHECK(analyses_seen(lib.database()) == static_cast<std::int64_t>(kTracks));
    }

    SECTION("and at least every so often") {
        constexpr std::size_t kTracks = 50;
        for (std::size_t i = 0; i < kTracks; ++i) {
            write_song(music / std::format("f{:02}.mp3", i), std::format("audio {}", i),
                       Sidecar{.hold = i == 10});
        }
        REQUIRE(lib.scan(kT1).whole);
        library::AnalyzeOptions options = Storage::analyze_options(kA1);
        options.batch_time = 100ms;
        BackgroundRun run{lib, options};
        REQUIRE(eventually([&] { return lib.analyst().holding() == 1 || run.done(); }, 60s));
        REQUIRE(lib.analyst().holding() == 1);
        CHECK(eventually([&] { return analyses_seen(lib.database()) == kTracks - 1; }, 10s));
        CHECK(lib.analyst().holding() == 1);
        CHECK(run.finish().whole);
        CHECK(analyses_seen(lib.database()) == static_cast<std::int64_t>(kTracks));
    }
}

TEST_CASE("Analysis storage: a scan doesn't analyze", "[analysis-storage]") {
    Storage lib;
    const fs::path music = lib.add_folder("music");
    const fs::path other = lib.add_folder("other");
    write_song(music / "kept.mp3", "audio kept");
    write_song(music / "retagged.mp3", "audio retagged");
    write_song(music / "moving.mp3", "audio moving");
    write_song(music / "going.mp3", "audio going");
    write_song(music / "reencoded.mp3", "audio old");
    REQUIRE(lib.scan(kT1).whole);
    REQUIRE(lib.analyze(kA1).whole);
    const std::vector<library::StoredAnalysis> before = lib.analyses();
    const std::vector<fs::path> files = cache_files(lib.cache());
    std::vector<std::string> bytes;
    bytes.reserve(files.size());
    for (const fs::path& file : files) {
        bytes.push_back(bytes_of(file).value_or(""));
    }

    // Retagged, moved to another folder, deleted, and given other audio; then
    // a full scan.
    Script retagged = song("audio retagged");
    retagged.tags.front() = "new title";
    rewrite(music / "retagged.mp3", retagged);
    fs::rename(music / "moving.mp3", other / "moving.mp3");
    fs::remove(music / "going.mp3");
    rewrite(music / "reencoded.mp3", song("audio new"));
    write_song(other / "new.mp3", "audio brand new");
    REQUIRE(lib.scan(kT2).whole);
    ks::library::ScanOptions full = Library::options(kT3);
    full.full = true;
    REQUIRE(lib.scan(full).whole);

    CHECK(lib.analyses() == before);
    CHECK(cache_files(lib.cache()) == files);
    for (std::size_t i = 0; i < files.size(); ++i) {
        CAPTURE(files.at(i));
        CHECK(bytes_of(files.at(i)).value_or("") == bytes.at(i));
    }
    CHECK(lib.analyst().asks().size() == 5);
}
