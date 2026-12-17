// SPDX-License-Identifier: GPL-3.0-or-later
#include "analyze.h"

#include <ks/analysis/results.h>
#include <ks/analysis/versions.h>
#include <ks/client/analysis.h>
#include <ks/client/session.h>
#include <ks/ipc/messages.h>
#include <ks/library/analyze.h>
#include <ks/library/database.h>
#include <ks/library/scan.h>
#include <ks/library_app/run.h>

#include "answering.h"
#include "text.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <format>
#include <memory>
#include <optional>
#include <ostream>
#include <string>
#include <string_view>
#include <utility>

namespace ks::library_app {

namespace {

/// The real limits (specs/analysis-storage/spec.md requirements 17, 18, and
/// 22): the scan's.
constexpr std::chrono::milliseconds kFirstRetry{1'000};
constexpr std::chrono::milliseconds kSecondRetry{5'000};
constexpr std::size_t kBatchTracks = 500;
constexpr std::chrono::milliseconds kBatchTime{2'000};
constexpr std::chrono::milliseconds kProgressEvery{10'000};

/// A library::Analyst over a session with kool_spin, which decides when
/// kool_spin has stopped answering as `ks-library read` does, and copies and
/// checks each analysis segment (requirements 16 and 25).
class SessionAnalyst final : public library::Analyst {
public:
    explicit SessionAnalyst(client::Session session) : session_{std::move(session)} {}

    std::expected<std::uint32_t, library::ReaderFailure> start_analysis(int file) override {
        if (owed_ == 0) {
            // The quiet is counted from the first answer owed.
            answering_.heard(Answering::Clock::now());
        }
        const client::Result<std::uint32_t> id = session_.start_analysis(file);
        if (id) {
            ++owed_;
            return *id;
        }
        if (!session_.connected()) {
            return std::unexpected{library::ReaderFailure{.error = library::ReaderError::Lost,
                                                          .message = lost_line(id.error())}};
        }
        return std::unexpected{library::ReaderFailure{.error = library::ReaderError::Other,
                                                      .message = id.error().text}};
    }

    std::expected<library::AnalysisAnswer, library::ReaderFailure>
    next_analysis(std::chrono::milliseconds timeout) override {
        client::Result<client::AnalysisAnswer> answer = session_.next_analysis(timeout);
        if (answer) {
            answering_.heard(Answering::Clock::now());
            if (owed_ > 0) {
                --owed_;
            }
            return library::AnalysisAnswer{.request_id = answer->request_id,
                                           .result = copied(std::move(answer->result))};
        }
        switch (answer.error().kind) {
        case client::ErrorKind::Timeout:
            if (std::optional<std::string> lost =
                    answering_.check(session_, Answering::Clock::now())) {
                return std::unexpected{library::ReaderFailure{.error = library::ReaderError::Lost,
                                                              .message = std::move(*lost)}};
            }
            return std::unexpected{library::ReaderFailure{.error = library::ReaderError::Timeout,
                                                          .message = answer.error().text}};
        case client::ErrorKind::InvalidArgument:
            // No answer is owed.
            return std::unexpected{library::ReaderFailure{.error = library::ReaderError::Other,
                                                          .message = answer.error().text}};
        default:
            return std::unexpected{library::ReaderFailure{.error = library::ReaderError::Lost,
                                                          .message = lost_line(answer.error())}};
        }
    }

private:
    /// What the worker found, copied out of its segment, which is then
    /// closed; a segment that read_analysis() refuses is a refusal
    /// (requirement 16).
    static std::expected<library::AnalyzedFile, ipc::msg::Error>
    copied(std::expected<client::AnalyzedFile, ipc::msg::Error> result) {
        if (!result) {
            return std::unexpected{std::move(result.error())};
        }
        std::expected<analysis::Analysis, std::string> found =
            client::read_analysis(result->segment.get(), result->analysis);
        if (!found) {
            return std::unexpected{ipc::msg::Error{.code = ipc::ErrorCode::Refused,
                                                   .text = "invalid analysis: " + found.error()}};
        }
        return library::AnalyzedFile{.summary = result->analysis, .analysis = std::move(*found)};
    }

    client::Session session_;
    Answering answering_{Answering::Clock::now()};
    /// Answers owed: start_analysis()s not yet answered.
    std::size_t owed_ = 0;
};

} // namespace

int analyze_tracks(library::Database& database, const std::filesystem::path& runtime_dir,
                   const std::filesystem::path& cache_folder, const AnalyzeTracks& request,
                   std::ostream& out, std::ostream& err) {
    const library::AnalyzeOptions options{
        .folders = request.folders,
        .all = request.all,
        .start = std::chrono::system_clock::now(),
        .versions = library::AnalyzerVersions{.beats = analysis::kBeatsVersion,
                                              .loudness = analysis::kLoudnessVersion,
                                              .waveform = analysis::kWaveformVersion},
        .first_retry = kFirstRetry,
        .second_retry = kSecondRetry,
        .batch_tracks = kBatchTracks,
        .batch_time = kBatchTime,
        .progress_every = kProgressEvery,
        .on_message =
            [&err](std::string_view line) {
                err << "ks-library: " << one_line(line) << '\n';
                err.flush();
            },
        .on_commit = {},
    };
    const library::ConnectAnalyst connect =
        [&runtime_dir]() -> std::expected<std::unique_ptr<library::Analyst>, std::string> {
        client::Result<client::Session> session =
            client::Session::connect("ks-library", runtime_dir);
        if (!session) {
            return std::unexpected{std::format("can't reach kool_spin in {}: {}",
                                               runtime_dir.string(), session.error().text)};
        }
        return std::make_unique<SessionAnalyst>(std::move(*session));
    };

    const std::expected<library::AnalyzeReport, library::AnalyzeFailure> report =
        library::analyze(database, cache_folder, options, connect);
    if (!report) {
        err << "ks-library: " << one_line(report.error().message) << '\n';
        return kExitFailed;
    }
    if (report->counts.tracks > 0) {
        out << library::describe(report->counts) << '\n';
    }
    out.flush();
    if (!out) {
        err << "ks-library: can't write to standard output\n";
        return kExitFailed;
    }
    return report->whole ? kExitOk : kExitFailed;
}

} // namespace ks::library_app
