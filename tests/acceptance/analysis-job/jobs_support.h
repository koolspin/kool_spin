// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Shared by specs/analysis-job/spec.md's tests through kool_spin: scripts for
// ks_fake_analysis_worker, sending AnalyzeFile and ReadFile, and collecting
// the answers with their descriptors. Built on the track-loading tests'
// sessions.

#include <ks/ipc/connection.h>
#include <ks/ipc/fd.h>
#include <ks/ipc/messages.h>

#include "decode_support.h"
#include "logs_support.h"
#include "processes_support.h"
#include "tracks_support.h"
#include <catch2/catch_test_macros.hpp>
#include <sys/types.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <variant>
#include <vector>

namespace ks::analysis_job::test {

using processes::test::eventually;
using processes::test::Milliseconds;
using track_loading::test::Session;
using track_loading::test::TrackClient;

inline constexpr std::string_view kFakeAnalysisWorkerPath = KS_FAKE_ANALYSIS_WORKER_PATH;

/// How long a test watches that nothing more happens.
inline constexpr Milliseconds kQuiet{500};

/// How long a test waits for answers: each may need a worker started, and an
/// analysis run, under a sanitizer, on a busy machine.
inline constexpr Milliseconds kAnswerWait{60'000};

/// The text of the file at `path`; empty if it can't be read.
inline std::string contents(const std::filesystem::path& path) {
    std::ifstream in{path, std::ios::binary};
    return std::string{std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}};
}

/// A job for ks_fake_analysis_worker: the file it reads, and the files
/// through which the test watches it and lets it go.
struct FakeJob {
    /// The script.
    std::filesystem::path file;
    /// Exists once its worker has the job, and holds the worker's process ID.
    std::filesystem::path started;
    /// A held job goes on once this exists.
    std::filesystem::path go;
    /// Exists once the worker has sent its answer.
    std::filesystem::path answered;
    /// A lingering worker exits once this exists.
    std::filesystem::path leave;

    /// Its worker's process ID, or nothing if it hasn't started.
    [[nodiscard]] std::optional<pid_t> worker() const {
        std::ifstream in{started};
        pid_t pid = 0;
        if (!(in >> pid) || pid <= 0) {
            return std::nullopt;
        }
        return pid;
    }

    void let_go() const { logs::test::write_file(go, ""); }
    void let_leave() const { logs::test::write_file(leave, ""); }
};

/// What a fake job does.
struct Fake {
    /// "analyze <bpm>", "analyze-backwards", "bad-analysis", "read <title>",
    /// "refuse <text>", "crash", or "hang".
    std::string end = "analyze 120";
    /// Waits for FakeJob::let_go() first.
    bool held = false;
    /// After answering, waits for FakeJob::let_leave() before exiting.
    bool linger = false;
    /// Only SIGKILL stops it.
    bool ignore_sigterm = false;
};

/// Writes the fake job `name` in `dir`.
inline FakeJob make_job(const std::filesystem::path& dir, const std::string& name,
                        const Fake& fake = {}) {
    FakeJob job{.file = dir / (name + ".job"),
                .started = dir / (name + ".started"),
                .go = dir / (name + ".go"),
                .answered = dir / (name + ".answered"),
                .leave = dir / (name + ".leave")};
    std::string text = "ks-fake-job\nstarted " + job.started.string() + "\nanswered " +
                       job.answered.string() + "\n";
    if (fake.held) {
        text += "wait " + job.go.string() + "\n";
    }
    if (fake.linger) {
        text += "linger " + job.leave.string() + "\n";
    }
    if (fake.ignore_sigterm) {
        text += "ignore-sigterm\n";
    }
    text += "end " + fake.end + "\n";
    logs::test::write_file(job.file, text);
    return job;
}

/// Which of `jobs` have started, by index.
inline std::vector<std::size_t> started(const std::vector<FakeJob>& jobs) {
    std::vector<std::size_t> indices;
    for (std::size_t i = 0; i < jobs.size(); ++i) {
        if (jobs.at(i).worker()) {
            indices.push_back(i);
        }
    }
    return indices;
}

/// True if exactly the jobs `expected` have started within 5 s, and no other
/// does for kQuiet.
inline bool only_started(const std::vector<FakeJob>& jobs,
                         const std::vector<std::size_t>& expected) {
    if (!eventually([&] { return started(jobs) == expected; })) {
        return false;
    }
    std::this_thread::sleep_for(kQuiet);
    return started(jobs) == expected;
}

/// Sends `body`, a ReadFile or an AnalyzeFile, with the descriptor `file`,
/// and returns its request ID.
template <typename Body>
std::uint32_t send_job(TrackClient& client, int file) {
    const std::uint32_t id = client.next_request++;
    const std::array<int, 1> fds{file};
    REQUIRE(processes::test::send(client.connection, ipc::Message{.request_id = id, .body = Body{}},
                                  fds));
    return id;
}

/// Sends an AnalyzeFile for the file at `path`, and returns its request ID.
inline std::uint32_t send_analysis(TrackClient& client, const std::filesystem::path& path) {
    const ipc::Fd file = decode::test::open_file(path);
    REQUIRE(file.get() >= 0);
    return send_job<ipc::msg::AnalyzeFile>(client, file.get());
}

/// Sends a ReadFile for the file at `path`, and returns its request ID.
inline std::uint32_t send_read(TrackClient& client, const std::filesystem::path& path) {
    const ipc::Fd file = decode::test::open_file(path);
    REQUIRE(file.get() >= 0);
    return send_job<ipc::msg::ReadFile>(client, file.get());
}

/// An answer, with its descriptors.
struct Answer {
    ipc::Message message;
    std::vector<ipc::Fd> fds;
};

/// The answers a client has had, by request ID.
using Answers = std::map<std::uint32_t, Answer>;

/// Reads `client`'s messages until `count` requests have been answered, or
/// `timeout` passes, adding them to `into`. Notifications are skipped. Fails
/// the test if a request is answered twice.
inline void collect(TrackClient& client, std::size_t count, Answers& into,
                    Milliseconds timeout = kAnswerWait) {
    static_cast<void>(eventually(
        [&] {
            while (into.size() < count) {
                std::expected<std::optional<ipc::ReceivedFrame>, ipc::ConnectionFailure> frame =
                    client.connection.receive();
                if (!frame || !*frame) {
                    return !frame.has_value();
                }
                std::expected<ipc::Message, ipc::MessageError> message =
                    ipc::decode((*frame)->frame);
                REQUIRE(message.has_value());
                if (message->request_id == 0) {
                    continue;
                }
                const std::uint32_t id = message->request_id;
                CAPTURE(id);
                REQUIRE(into.emplace(id, Answer{.message = std::move(*message),
                                                .fds = std::move((*frame)->fds)})
                            .second);
            }
            return true;
        },
        timeout));
}

/// The answers to `count` requests, as collect() reads them.
inline Answers answers(TrackClient& client, std::size_t count, Milliseconds timeout = kAnswerWait) {
    Answers result;
    collect(client, count, result, timeout);
    return result;
}

/// The answer to request `id` in `all`: "analyzed: <bpm>" for a
/// FileAnalyzed, with its BPM to two decimals; "read: <title>" for a
/// FileRead; "refused: ", "unavailable: ", "not supported: ", or "error: "
/// and the text for an Error; "none"; or "other".
inline std::string outcome(const Answers& all, std::uint32_t id) {
    const auto found = all.find(id);
    if (found == all.end()) {
        return "none";
    }
    const ipc::Message& message = found->second.message;
    if (const auto* const analyzed = std::get_if<ipc::msg::FileAnalyzed>(&message.body)) {
        return std::format("analyzed: {:.2f}", analyzed->analysis.bpm);
    }
    if (const auto* const read = std::get_if<ipc::msg::FileRead>(&message.body)) {
        return "read: " + read->tags.front();
    }
    if (const auto* const error = std::get_if<ipc::msg::Error>(&message.body)) {
        switch (error->code) {
        case ipc::ErrorCode::Refused:
            return "refused: " + error->text;
        case ipc::ErrorCode::Unavailable:
            return "unavailable: " + error->text;
        case ipc::ErrorCode::NotSupported:
            return "not supported: " + error->text;
        default:
            return "error: " + error->text;
        }
    }
    return "other";
}

/// The outcome of the next answer `client` gets, which must be to `id`.
inline std::string next_outcome(TrackClient& client, std::uint32_t id,
                                Milliseconds timeout = kAnswerWait) {
    return outcome(answers(client, 1, timeout), id);
}

} // namespace ks::analysis_job::test
