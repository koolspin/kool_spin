// SPDX-License-Identifier: GPL-3.0-or-later
// Analyzing the library (specs/analysis-storage/spec.md requirements 10 to
// 24): the plan (analyze_plan.cpp), then asking for each track that needs
// analyzing, and storing the answers, in the cache and a batch to a
// transaction.

#include <ks/library/analyze.h>

#include <ks/ipc/messages.h>
#include <ks/library/analysis_cache.h>
#include <ks/library/database.h>

#include "analyze_plan.h"
#include "lookup.h"
#include "reading.h"
#include <SQLiteCpp/Database.h>
#include <SQLiteCpp/Statement.h>
#include <sqlite3.h>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <expected>
#include <filesystem>
#include <format>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace ks::library {

namespace {

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;
using detail::printable;

/// How long to wait for an answer while no batch is open.
constexpr std::chrono::milliseconds kIdleWait{1'000};

/// Rolls back the connection's open transaction, if it has one.
void roll_back(SQLite::Database& db) noexcept {
    if (::sqlite3_get_autocommit(db.getHandle()) != 0) {
        return;
    }
    static_cast<void>(db.tryExec("ROLLBACK"));
}

std::string versions_text(const AnalyzerVersions& versions) {
    return std::format("{}.{}.{}", versions.beats, versions.loudness, versions.waveform);
}

/// The statement and the transaction that analyses are written with
/// (requirements 2 and 18).
class Writer {
public:
    Writer(SQLite::Database& db, const AnalyzeOptions& options)
        : db_{&db}, options_{&options},
          analyzed_at_{
              std::chrono::floor<std::chrono::seconds>(options.start).time_since_epoch().count()},
          store_{db, "INSERT OR REPLACE INTO analyses (track_id, beats_version, loudness_version, "
                     "waveform_version, analyzed_at, refused, sample_rate, frames, bpm, "
                     "first_beat, beats, integrated, loudness_range, true_peak, points) "
                     "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)"} {}

    /// Stores `found` as `track`'s result, replacing what it had.
    void result(std::int64_t track, const ipc::msg::Analysis& found) {
        begin();
        bind_common(track);
        store_.bind(6);
        store_.bind(7, static_cast<std::int64_t>(found.sample_rate));
        store_.bind(8, static_cast<std::int64_t>(found.frames));
        if (found.has_grid) {
            store_.bind(9, found.bpm);
            store_.bind(10, found.first_beat);
        } else {
            store_.bind(9);
            store_.bind(10);
        }
        store_.bind(11, static_cast<std::int64_t>(found.beats));
        if (found.has_integrated) {
            store_.bind(12, found.integrated);
        } else {
            store_.bind(12);
        }
        store_.bind(13, found.range);
        if (found.has_true_peak) {
            store_.bind(14, found.true_peak);
        } else {
            store_.bind(14);
        }
        store_.bind(15, static_cast<std::int64_t>(found.points));
        store_.exec();
        store_.reset();
    }

    /// Stores a refusal for `track`, replacing what it had.
    void refuse(std::int64_t track, const std::string& why) {
        begin();
        bind_common(track);
        store_.bind(6, why);
        for (int parameter = 7; parameter <= 15; ++parameter) {
            store_.bind(parameter);
        }
        store_.exec();
        store_.reset();
    }

    /// Commits the open batch, if any.
    void commit() {
        if (!open_) {
            return;
        }
        db_->exec("COMMIT");
        open_ = false;
        if (options_->on_commit) {
            options_->on_commit(count_);
        }
        count_ = 0;
    }

    /// Whether the open batch is due: full, or open for `batch_time`.
    [[nodiscard]] bool due(Clock::time_point now) const noexcept {
        return open_ && (count_ >= options_->batch_tracks || now >= deadline_);
    }

    /// How long next_analysis() may wait: no longer than the open batch has
    /// left.
    [[nodiscard]] std::chrono::milliseconds wait(Clock::time_point now) const noexcept {
        if (!open_) {
            return kIdleWait;
        }
        if (now >= deadline_) {
            return std::chrono::milliseconds{0};
        }
        return std::min(kIdleWait, std::chrono::ceil<std::chrono::milliseconds>(deadline_ - now));
    }

private:
    void begin() {
        if (!open_) {
            db_->exec("BEGIN IMMEDIATE");
            open_ = true;
            count_ = 0;
            deadline_ = Clock::now() + options_->batch_time;
        }
        ++count_;
    }

    void bind_common(std::int64_t track) {
        store_.bind(1, track);
        store_.bind(2, static_cast<std::int64_t>(options_->versions.beats));
        store_.bind(3, static_cast<std::int64_t>(options_->versions.loudness));
        store_.bind(4, static_cast<std::int64_t>(options_->versions.waveform));
        store_.bind(5, analyzed_at_);
    }

    SQLite::Database* db_;
    const AnalyzeOptions* options_;
    std::int64_t analyzed_at_ = 0;
    SQLite::Statement store_;
    bool open_ = false;
    std::size_t count_ = 0;
    Clock::time_point deadline_;
};

/// One run of analyze(), once it has its plan.
class Run {
public:
    Run(SQLite::Database& db, const fs::path& cache_folder, const AnalyzeOptions& options,
        detail::AnalysisPlan plan)
        : writer_{db, options}, cache_folder_{&cache_folder}, options_{&options},
          plan_{std::move(plan)} {}

    AnalyzeReport run(const ConnectAnalyst& connect) && {
        report_.whole = true;
        for (const detail::CoveredFolder& folder : plan_.folders) {
            if (folder.offline) {
                say(std::format("{}: offline: {}", printable(folder.path),
                                printable(*folder.offline)));
                report_.whole = false;
            }
        }
        for (std::size_t i = 0; i < plan_.tracks.size(); ++i) {
            ++report_.counts.tracks;
            if (plan_.tracks.at(i).needs_analyzing) {
                to_ask_.push_back(i);
            } else {
                ++report_.counts.unchanged;
            }
        }
        connect_ = &connect;
        tries_.assign(plan_.tracks.size(), 0);
        next_progress_ = Clock::now() + options_->progress_every;
        for (;;) {
            ask_what_is_due();
            if (writer_.due(Clock::now())) {
                writer_.commit();
            }
            report_progress();
            if (waiting_.empty()) {
                if (retries_.empty()) {
                    break;
                }
                // Never wait for an answer that isn't owed: with only retries
                // left, sleep until the next is due (or a batch or progress
                // line is).
                std::this_thread::sleep_for(wait_for(Clock::now()));
                continue;
            }
            auto answer = analyst_->next_analysis(wait_for(Clock::now()));
            if (!answer) {
                if (answer.error().error == ReaderError::Timeout) {
                    continue;
                }
                lose(answer.error().message);
                break;
            }
            take(*answer);
        }
        writer_.commit();
        return std::move(report_);
    }

private:
    /// A track asked for: its index in the plan, and the file's path.
    struct Waiting {
        std::size_t track = 0;
        std::string path;
    };

    void say(std::string line) {
        if (options_->on_message) {
            options_->on_message(line);
        }
        report_.messages.push_back(std::move(line));
    }

    [[nodiscard]] const detail::PlannedTrack& track(std::size_t index) const {
        return plan_.tracks.at(index);
    }

    void unavailable(std::string_view path, std::string_view why) {
        say(std::format("{}: unavailable: {}", printable(path), printable(why)));
        count_unavailable();
    }

    void count_unavailable() {
        ++report_.counts.unavailable;
        report_.whole = false;
    }

    void changed(std::string_view path) {
        say(std::format("{}: changed since the last scan", printable(path)));
        ++report_.counts.changed;
        report_.whole = false;
    }

    /// How many answers a track may have that are Unavailable (requirement
    /// 17): the third is the last.
    static constexpr std::uint8_t kMostUnavailable = 3;

    /// Asks for the retries that are due, then for tracks not yet asked for,
    /// while fewer than kMaxClientLibraryJobs are waiting.
    void ask_what_is_due() {
        while (!stopped_ && waiting_.size() < ipc::kMaxClientLibraryJobs) {
            if (!retries_.empty() && retries_.begin()->first <= Clock::now()) {
                const std::size_t index = retries_.begin()->second;
                retries_.erase(retries_.begin());
                ask(index);
            } else if (next_ < to_ask_.size()) {
                ask(to_ask_.at(next_++));
            } else {
                break;
            }
        }
    }

    /// How long to wait for an answer, or sleep: until the open batch is
    /// due, the next retry (if it could be asked for), or the next progress
    /// line, whichever comes first.
    [[nodiscard]] std::chrono::milliseconds wait_for(Clock::time_point now) const {
        std::chrono::milliseconds wait = writer_.wait(now);
        const auto until = [now](Clock::time_point when) {
            return when <= now ? std::chrono::milliseconds{0}
                               : std::chrono::ceil<std::chrono::milliseconds>(when - now);
        };
        if (!retries_.empty() && waiting_.size() < ipc::kMaxClientLibraryJobs) {
            wait = std::min(wait, until(retries_.begin()->first));
        }
        if (progress_on()) {
            wait = std::min(wait, until(next_progress_));
        }
        return wait;
    }

    /// A non-positive progress_every gives no progress lines.
    [[nodiscard]] bool progress_on() const noexcept {
        return options_->progress_every > std::chrono::milliseconds{0};
    }

    /// Requirement 22: `analyzed <n> of <m> tracks`, every progress_every,
    /// where `<n>` counts the tracks answered and `<m>` those that need
    /// analyzing.
    void report_progress() {
        if (!progress_on()) {
            return;
        }
        const Clock::time_point now = Clock::now();
        if (now < next_progress_) {
            return;
        }
        const AnalyzeCounts& counts = report_.counts;
        say(std::format("analyzed {} of {} tracks",
                        counts.analyzed + counts.refused + counts.unavailable + counts.changed,
                        to_ask_.size()));
        while (next_progress_ <= now) {
            next_progress_ += options_->progress_every;
        }
    }

    /// Connects, the first time a track is about to be asked for
    /// (requirement 20). False if there's no analyst: the line is given, and
    /// every track not yet asked for is unavailable.
    bool connected() {
        if (analyst_) {
            return true;
        }
        auto made = *connect_ ? (*connect_)()
                              : std::expected<std::unique_ptr<Analyst>, std::string>{
                                    std::unexpected{std::string{"no way to reach kool_spin"}}};
        if (!made || *made == nullptr) {
            say(made ? std::string{"no way to reach kool_spin"} : printable(made.error()));
            return false;
        }
        analyst_ = std::move(*made);
        return true;
    }

    /// Chooses a file of the track at `index` and asks for it (requirement
    /// 12).
    void ask(std::size_t index) {
        auto chosen = detail::choose_file(track(index));
        if (!chosen) {
            const detail::NotChosen& not_chosen = chosen.error();
            if (not_chosen.reason == detail::NotChosenReason::Changed) {
                changed(not_chosen.path);
            } else {
                unavailable(not_chosen.path, not_chosen.why);
            }
            return;
        }
        if (!connected()) {
            count_unavailable();
            stop();
            return;
        }
        auto sent = analyst_->start_analysis(chosen->file.get());
        if (!sent) {
            if (sent.error().error == ReaderError::Lost) {
                count_unavailable();
                lose(sent.error().message);
                return;
            }
            unavailable(chosen->path, sent.error().message);
            return;
        }
        waiting_.insert_or_assign(*sent, Waiting{.track = index, .path = std::move(chosen->path)});
    }

    /// Stores an answer (requirements 13 to 17).
    void take(const AnalysisAnswer& answer) {
        const auto at = waiting_.find(answer.request_id);
        if (at == waiting_.end()) {
            return;
        }
        const Waiting asked = std::move(at->second);
        waiting_.erase(at);
        const detail::PlannedTrack& planned = track(asked.track);
        if (answer.result) {
            store(planned, asked.path, *answer.result);
            return;
        }
        const ipc::msg::Error& error = answer.result.error();
        if (error.code == ipc::ErrorCode::Refused) {
            writer_.refuse(planned.id, error.text);
            say(std::format("warning: {}: refused: {}", printable(asked.path),
                            printable(error.text)));
            ++report_.counts.refused;
            return;
        }
        if (error.code == ipc::ErrorCode::NotSupported) {
            // kool_spin is stopping (requirement 17): this track's line, and
            // nothing more is asked for.
            unavailable(asked.path, error.text);
            stop();
            return;
        }
        if (error.code == ipc::ErrorCode::Unavailable) {
            // Requirement 17: asked again, with its file opened again, after
            // first_retry, then after second_retry, counted from the answer.
            std::uint8_t& tries = tries_.at(asked.track);
            ++tries;
            if (tries < kMostUnavailable) {
                const std::chrono::milliseconds after =
                    tries == 1 ? options_->first_retry : options_->second_retry;
                retries_.emplace(Clock::now() + after, asked.track);
                return;
            }
        }
        unavailable(asked.path, error.text);
    }

    /// Stores what a worker found for `planned`, if it's of the track's audio
    /// and by the run's versions (requirements 13 to 15).
    void store(const detail::PlannedTrack& planned, std::string_view path,
               const AnalyzedFile& found) {
        const ipc::msg::Analysis& summary = found.summary;
        if (summary.hash_version != planned.hash_version ||
            detail::hash_bytes(summary.hash_high, summary.hash_low) != planned.hash) {
            changed(path);
            return;
        }
        const AnalyzerVersions versions{.beats = summary.beats_version,
                                        .loudness = summary.loudness_version,
                                        .waveform = summary.waveform_version};
        if (versions != options_->versions) {
            say(std::format("{}: analyzed by versions {}, not {}: is kool_spin from another build?",
                            printable(path), versions_text(versions),
                            versions_text(options_->versions)));
            count_unavailable();
            return;
        }
        const CacheContents contents{.hash = planned.hash,
                                     .hash_version = planned.hash_version,
                                     .beats_version = summary.beats_version,
                                     .waveform_version = summary.waveform_version,
                                     .sample_rate = summary.sample_rate,
                                     .frames = summary.frames,
                                     .beats = found.analysis.beats,
                                     .points = found.analysis.waveform.points};
        if (auto written = write_cache_file(*cache_folder_, contents); !written) {
            say(std::format("{}: can't write the analysis: {}", printable(path),
                            printable(written.error())));
            count_unavailable();
            return;
        }
        writer_.result(planned.id, summary);
        ++report_.counts.analyzed;
    }

    /// The analyst is lost (requirement 20): one line, and every track
    /// waiting or not yet asked for is unavailable.
    void lose(const std::string& message) {
        say(printable(message));
        stop();
    }

    /// Nothing more is asked for: every track waiting, waiting to be asked
    /// again, or not yet asked for is unavailable, without a line of its own.
    void stop() {
        stopped_ = true;
        for (std::size_t i = 0; i < waiting_.size() + retries_.size(); ++i) {
            count_unavailable();
        }
        waiting_.clear();
        retries_.clear();
        while (next_ < to_ask_.size()) {
            count_unavailable();
            ++next_;
        }
    }

    Writer writer_;
    const fs::path* cache_folder_;
    const AnalyzeOptions* options_;
    detail::AnalysisPlan plan_;
    const ConnectAnalyst* connect_ = nullptr;
    std::unique_ptr<Analyst> analyst_;
    AnalyzeReport report_;
    /// The indices of the tracks that need analyzing, in the plan's order.
    std::vector<std::size_t> to_ask_;
    std::size_t next_ = 0;
    /// The tracks asked for and not yet answered, by request ID.
    std::map<std::uint32_t, Waiting> waiting_;
    /// The tracks to ask for again, by when they're due (requirement 17).
    std::multimap<Clock::time_point, std::size_t> retries_;
    /// How many Unavailable answers each track has had, by its index in the
    /// plan.
    std::vector<std::uint8_t> tries_;
    Clock::time_point next_progress_;
    bool stopped_ = false;
};

} // namespace

std::expected<AnalyzeReport, AnalyzeFailure> analyze(Database& database,
                                                     const std::filesystem::path& cache_folder,
                                                     const AnalyzeOptions& options,
                                                     const ConnectAnalyst& connect) {
    if (database.read_only()) {
        return std::unexpected{
            AnalyzeFailure{.error = AnalyzeError::ReadOnly,
                           .message = "can't analyze: the library was opened read-only"}};
    }
    SQLite::Database* const db = database.connection();
    if (db == nullptr) {
        return std::unexpected{AnalyzeFailure{.error = AnalyzeError::Database,
                                              .message = "can't analyze: no database is open"}};
    }
    try {
        auto plan = detail::plan_analysis(*db, options.folders, cache_folder, options.all,
                                          options.versions);
        if (!plan) {
            return std::unexpected{std::move(plan.error())};
        }
        return Run{*db, cache_folder, options, std::move(*plan)}.run(connect);
    } catch (const std::exception& error) {
        roll_back(*db);
        return std::unexpected{
            AnalyzeFailure{.error = AnalyzeError::Database,
                           .message = std::format("can't analyze: {}", error.what())}};
    }
}

std::string describe(const AnalyzeCounts& counts) {
    return std::format("{} tracks: {} analyzed, {} refused, {} unavailable, {} changed, "
                       "{} unchanged",
                       counts.tracks, counts.analyzed, counts.refused, counts.unavailable,
                       counts.changed, counts.unchanged);
}

} // namespace ks::library
