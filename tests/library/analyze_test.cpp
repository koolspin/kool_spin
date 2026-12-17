// SPDX-License-Identifier: GPL-3.0-or-later
// analyze() (specs/analysis-storage/spec.md requirements 13 to 16, 18, 20,
// 22, and 23), on rows written by SQL, with an analyst of the test's own that
// answers in the order it's asked.

#include <ks/library/analyze.h>

#include <ks/library/analyses.h>
#include <ks/library/analysis_cache.h>
#include <ks/library/database.h>

#include "reading.h"
#include "walk.h"
#include <SQLiteCpp/SQLiteCpp.h>
#include <catch2/catch_test_macros.hpp>
#include <sys/stat.h>
#include <unistd.h>

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <expected>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace {

namespace fs = std::filesystem;
using ks::library::AnalysisAnswer;
using ks::library::Analyst;
using ks::library::AnalyzedFile;
using ks::library::AnalyzeOptions;
using ks::library::AnalyzerVersions;
using ks::library::ReaderError;
using ks::library::ReaderFailure;

/// A new, empty directory, removed with everything in it at the end.
class TempDir {
public:
    TempDir() {
        std::string name = (fs::temp_directory_path() / "ks-analyze-XXXXXX").string();
        if (::mkdtemp(name.data()) != nullptr) {
            path_ = name;
        }
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
    TempDir(TempDir&&) = delete;
    TempDir& operator=(TempDir&&) = delete;
    ~TempDir() {
        if (!path_.empty()) {
            std::error_code ignored;
            fs::remove_all(path_, ignored);
        }
    }

    [[nodiscard]] const fs::path& path() const noexcept { return path_; }

private:
    fs::path path_;
};

/// Track `id`'s hash: high half `id`, low half `id + 100`.
std::array<std::uint8_t, 16> hash_of(std::uint64_t id) {
    return ks::library::detail::hash_bytes(id, id + 100);
}

/// What a worker finds for track `id`, with `versions`: 2 beats, and the
/// points of 1,000 frames at 1,000 Hz.
AnalyzedFile found_for(std::uint64_t id, const AnalyzerVersions& versions) {
    AnalyzedFile found;
    found.analysis.frames = 1'000;
    found.analysis.beats = {10, 600};
    found.analysis.waveform.frames_per_point = 10;
    found.analysis.waveform.points.resize(100,
                                          ks::ipc::WaveformPoint{.low = 1, .mid = 2, .high = 3});
    found.summary = ks::ipc::msg::Analysis{
        .hash_low = id + 100,
        .hash_high = id,
        .hash_version = 2,
        .beats_version = versions.beats,
        .loudness_version = versions.loudness,
        .waveform_version = versions.waveform,
        .sample_rate = 1'000,
        .frames = 1'000,
        .has_grid = true,
        .bpm = 120.0,
        .first_beat = 10.0,
        .beats = 2,
        .has_integrated = false,
        .integrated = 0.0,
        .range = 4.0,
        .has_true_peak = true,
        .true_peak = -1.0,
        .frames_per_point = 10,
        .points = 100,
    };
    return found;
}

/// An analyst that gives the next of its answers to each ask, at once.
class ScriptedAnalyst final : public Analyst {
public:
    using Answer = std::expected<AnalyzedFile, ks::ipc::msg::Error>;

    explicit ScriptedAnalyst(std::deque<Answer> answers) : answers_{std::move(answers)} {}

    std::expected<std::uint32_t, ReaderFailure> start_analysis(int /*file*/) override {
        REQUIRE(!answers_.empty());
        ready_.push_back(
            AnalysisAnswer{.request_id = next_id_, .result = std::move(answers_.front())});
        answers_.pop_front();
        return next_id_++;
    }

    std::expected<AnalysisAnswer, ReaderFailure>
    next_analysis(std::chrono::milliseconds /*timeout*/) override {
        if (ready_.empty()) {
            return std::unexpected{
                ReaderFailure{.error = ReaderError::Lost, .message = "nothing owed"}};
        }
        AnalysisAnswer answer = std::move(ready_.front());
        ready_.pop_front();
        return answer;
    }

private:
    std::deque<Answer> answers_;
    std::deque<AnalysisAnswer> ready_;
    std::uint32_t next_id_ = 1;
};

/// A library with one music folder, `<dir>/music`, and a cache folder.
class Library {
public:
    Library() {
        REQUIRE(!dir_.path().empty());
        auto opened = ks::library::open_writer(folder(), true);
        REQUIRE(opened.has_value());
        database_ = std::make_unique<ks::library::Database>(std::move(opened).value());
        fs::create_directory(music());
        fs::create_directory(cache());
        db().exec("INSERT INTO music_folders (id, path, added_at) VALUES (1, '" + music().string() +
                  "', 0)");
    }

    [[nodiscard]] ks::library::Database& database() { return *database_; }
    [[nodiscard]] SQLite::Database& db() { return *database_->connection(); }
    [[nodiscard]] fs::path folder() const { return dir_.path() / "library"; }
    [[nodiscard]] fs::path music() const { return dir_.path() / "music"; }
    [[nodiscard]] fs::path cache() const { return dir_.path() / "cache"; }

    /// Adds track `id`, and a file of it, `<id>.mp3`, with its row's status
    /// the file's.
    void track(std::uint64_t id) {
        const auto hash = hash_of(id);
        SQLite::Statement add{db(), "INSERT INTO tracks (id, hash, hash_version, codec, "
                                    "sample_rate, channels, frames) VALUES (?, ?, 2, 'mp3', "
                                    "1000, 2, 1000)"};
        add.bind(1, static_cast<std::int64_t>(id));
        add.bind(2, hash.data(), static_cast<int>(hash.size()));
        add.exec();

        const std::string name = std::to_string(id) + ".mp3";
        std::ofstream{music() / name} << "audio " << id;
        struct stat info{};
        REQUIRE(::stat((music() / name).c_str(), &info) == 0);
        const ks::library::detail::FileStatus status = ks::library::detail::status_of(info);
        SQLite::Statement file{
            db(), "INSERT INTO files (folder_id, path, size, mtime_ns, ctime_ns, added_at, "
                  "track_id, title, artist, album, album_artist, genre, comment, composer, "
                  "remixer, label, grouping, year, track_number, bpm, initial_key) VALUES (1, ?, "
                  "?, ?, ?, 0, ?, '', '', '', '', '', '', '', '', '', '', '', '', '', '')"};
        file.bind(1, name);
        file.bind(2, status.size);
        file.bind(3, status.mtime_ns);
        file.bind(4, status.ctime_ns);
        file.bind(5, static_cast<std::int64_t>(id));
        file.exec();
    }

private:
    TempDir dir_;
    std::unique_ptr<ks::library::Database> database_;
};

ks::ipc::msg::Error error(ks::ipc::ErrorCode code, std::string text) {
    return ks::ipc::msg::Error{.code = code, .text = std::move(text)};
}

} // namespace

TEST_CASE("analyze: storing each kind of answer", "[library][analyze]") {
    Library library;
    for (std::uint64_t id = 1; id <= 5; ++id) {
        library.track(id);
    }
    const AnalyzerVersions versions{.beats = 3, .loudness = 4, .waveform = 5};
    std::deque<ScriptedAnalyst::Answer> answers;
    answers.emplace_back(found_for(1, versions));
    answers.emplace_back(std::unexpected{error(ks::ipc::ErrorCode::Refused, "can't decode")});
    answers.emplace_back(found_for(9, versions));
    answers.emplace_back(found_for(4, AnalyzerVersions{.beats = 1, .loudness = 4, .waveform = 5}));
    answers.emplace_back(std::unexpected{error(ks::ipc::ErrorCode::Unavailable, "busy")});

    AnalyzeOptions options;
    options.versions = versions;
    options.start = std::chrono::sys_seconds{std::chrono::seconds{1'700'000'000}} +
                    std::chrono::milliseconds{700};
    options.progress_every = std::chrono::milliseconds{0};
    std::vector<std::string> said;
    options.on_message = [&said](std::string_view line) { said.emplace_back(line); };
    std::size_t committed = 0;
    options.on_commit = [&committed](std::size_t count) { committed += count; };
    int connects = 0;
    const ks::library::ConnectAnalyst connect =
        [&]() -> std::expected<std::unique_ptr<Analyst>, std::string> {
        ++connects;
        return std::make_unique<ScriptedAnalyst>(std::move(answers));
    };

    auto report = ks::library::analyze(library.database(), library.cache(), options, connect);
    REQUIRE(report.has_value());
    CHECK(connects == 1);
    CHECK(committed == 2);
    CHECK(ks::library::describe(report->counts) ==
          "5 tracks: 1 analyzed, 1 refused, 2 unavailable, 1 changed, 0 unchanged");
    CHECK_FALSE(report->whole);
    CHECK(report->messages == said);
    const std::string music = library.music().string();
    CHECK(said == std::vector<std::string>{
                      "warning: " + music + "/2.mp3: refused: can't decode",
                      music + "/3.mp3: changed since the last scan",
                      music + "/4.mp3: analyzed by versions 1.4.5, not 3.4.5: is kool_spin from "
                              "another build?",
                      music + "/5.mp3: unavailable: busy",
                  });

    const auto stored = ks::library::list_analyses(library.database());
    REQUIRE(stored.has_value());
    REQUIRE(stored->size() == 2);
    const ks::library::StoredAnalysis& result = stored->at(0);
    CHECK(result.track_id == 1);
    CHECK(result.beats_version == 3);
    CHECK(result.loudness_version == 4);
    CHECK(result.waveform_version == 5);
    CHECK(result.analyzed_at == std::chrono::sys_seconds{std::chrono::seconds{1'700'000'000}});
    CHECK_FALSE(result.refused.has_value());
    CHECK(result.sample_rate == 1'000U);
    CHECK(result.frames == 1'000U);
    CHECK(result.bpm == 120.0);
    CHECK(result.first_beat == 10.0);
    CHECK(result.beats == 2U);
    CHECK_FALSE(result.integrated.has_value());
    CHECK(result.loudness_range == 4.0);
    CHECK(result.true_peak == -1.0);
    CHECK(result.points == 100U);
    const ks::library::StoredAnalysis& refusal = stored->at(1);
    CHECK(refusal.track_id == 2);
    CHECK(refusal.refused == "can't decode");
    CHECK_FALSE(refusal.sample_rate.has_value());

    const ks::library::CacheHeader header{.hash = hash_of(1),
                                          .hash_version = 2,
                                          .beats_version = 3,
                                          .waveform_version = 5,
                                          .sample_rate = 1'000,
                                          .frames = 1'000,
                                          .beats = 2,
                                          .points = 100};
    const auto contents = ks::library::read_cache_file(library.cache(), header);
    REQUIRE(contents.has_value());
    CHECK(contents->beats == std::vector<std::uint64_t>{10, 600});
    CHECK_FALSE(fs::exists(ks::library::cache_file_path(library.cache(), hash_of(9), 2)));
    CHECK_FALSE(fs::exists(ks::library::cache_file_path(library.cache(), hash_of(4), 2)));

    SECTION("a second run asks for the tracks that weren't stored, and only them") {
        std::deque<ScriptedAnalyst::Answer> again;
        for (const std::uint64_t id : {3U, 4U, 5U}) {
            again.emplace_back(found_for(id, versions));
        }
        const ks::library::ConnectAnalyst reconnect =
            [&]() -> std::expected<std::unique_ptr<Analyst>, std::string> {
            return std::make_unique<ScriptedAnalyst>(std::move(again));
        };
        said.clear();
        auto second = ks::library::analyze(library.database(), library.cache(), options, reconnect);
        REQUIRE(second.has_value());
        CHECK(ks::library::describe(second->counts) ==
              "5 tracks: 3 analyzed, 0 refused, 0 unavailable, 0 changed, 2 unchanged");
        CHECK(second->whole);
        CHECK(said.empty());
    }
}

TEST_CASE("analyze: nothing to ask for never connects", "[library][analyze]") {
    Library library;
    int connects = 0;
    const ks::library::ConnectAnalyst connect =
        [&]() -> std::expected<std::unique_ptr<Analyst>, std::string> {
        ++connects;
        return std::unexpected{std::string{"unreachable"}};
    };
    const AnalyzeOptions options;

    SECTION("no tracks") {
        auto report = ks::library::analyze(library.database(), library.cache(), options, connect);
        REQUIRE(report.has_value());
        CHECK(report->counts == ks::library::AnalyzeCounts{});
        CHECK(report->whole);
    }
    SECTION("a track that can't be connected for is unavailable") {
        library.track(1);
        library.track(2);
        auto report = ks::library::analyze(library.database(), library.cache(), options, connect);
        REQUIRE(report.has_value());
        CHECK(connects == 1);
        CHECK(report->counts.unavailable == 2);
        CHECK(report->messages == std::vector<std::string>{"unreachable"});
        CHECK_FALSE(report->whole);
    }
    CHECK(connects <= 1);
}

TEST_CASE("analyze: a read-only library is refused", "[library][analyze]") {
    const Library library;
    auto reader = ks::library::open_reader(library.folder(), true);
    REQUIRE(reader.has_value());
    auto report = ks::library::analyze(*reader, library.cache(), AnalyzeOptions{}, {});
    REQUIRE_FALSE(report.has_value());
    CHECK(report.error().error == ks::library::AnalyzeError::ReadOnly);
}
