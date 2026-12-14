// SPDX-License-Identifier: GPL-3.0-or-later
#include "scan.h"

#include <ks/client/session.h>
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

/// The real limits (requirements 18, 20, and 26).
constexpr std::chrono::milliseconds kFirstRetry{1'000};
constexpr std::chrono::milliseconds kSecondRetry{5'000};
constexpr std::size_t kBatchFiles = 500;
constexpr std::chrono::milliseconds kBatchTime{2'000};
constexpr std::chrono::milliseconds kProgressEvery{10'000};

/// A library::Reader over a session with kool_spin, which decides when
/// kool_spin has stopped answering as `ks-library read` does.
class SessionReader final : public library::Reader {
public:
    explicit SessionReader(client::Session session) : session_{std::move(session)} {}

    std::expected<std::uint32_t, library::ReaderFailure> start_read(int file) override {
        if (owed_ == 0) {
            // The quiet is counted from the first answer owed.
            answering_.heard(Answering::Clock::now());
        }
        const client::Result<std::uint32_t> id = session_.start_read(file);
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

    std::expected<library::ReadAnswer, library::ReaderFailure>
    next_read(std::chrono::milliseconds timeout) override {
        client::Result<client::ReadAnswer> answer = session_.next_read(timeout);
        if (answer) {
            answering_.heard(Answering::Clock::now());
            if (owed_ > 0) {
                --owed_;
            }
            return library::ReadAnswer{.request_id = answer->request_id,
                                       .result = std::move(answer->result)};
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
    client::Session session_;
    Answering answering_{Answering::Clock::now()};
    /// Answers owed: start_read()s not yet answered.
    std::size_t owed_ = 0;
};

} // namespace

int scan_folders(library::Database& database, const std::filesystem::path& runtime_dir,
                 const ScanFolders& request, std::ostream& out, std::ostream& err) {
    const library::ScanOptions options{
        .folders = request.folders,
        .full = request.full,
        .start = std::chrono::system_clock::now(),
        .first_retry = kFirstRetry,
        .second_retry = kSecondRetry,
        .batch_files = kBatchFiles,
        .batch_time = kBatchTime,
        .progress_every = kProgressEvery,
        .on_message =
            [&err](std::string_view line) {
                err << "ks-library: " << one_line(line) << '\n';
                err.flush();
            },
        .on_commit = {},
    };
    const library::Connect connect =
        [&runtime_dir]() -> std::expected<std::unique_ptr<library::Reader>, std::string> {
        client::Result<client::Session> session =
            client::Session::connect("ks-library", runtime_dir);
        if (!session) {
            return std::unexpected{std::format("can't reach kool_spin in {}: {}",
                                               runtime_dir.string(), session.error().text)};
        }
        return std::make_unique<SessionReader>(std::move(*session));
    };

    const std::expected<library::ScanReport, library::ScanFailure> report =
        library::scan(database, options, connect);
    if (!report) {
        err << "ks-library: " << one_line(report.error().message) << '\n';
        return kExitFailed;
    }
    for (const library::FolderReport& folder : report->folders) {
        if (!folder.offline) {
            out << one_line(library::describe(folder)) << '\n';
        }
    }
    out.flush();
    if (!out) {
        err << "ks-library: can't write to standard output\n";
        return kExitFailed;
    }
    return report->whole ? kExitOk : kExitFailed;
}

} // namespace ks::library_app
