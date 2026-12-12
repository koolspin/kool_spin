// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Shared by specs/library-jobs/spec.md's acceptance tests: scripts for
// ks_fake_library_worker, jobs that are held until the test lets them go,
// sending ReadFile, and collecting the answers. Built on the track-loading
// tests' helpers.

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
#include <filesystem>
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

namespace ks::library_jobs::test {

using processes::test::eventually;
using processes::test::Milliseconds;
using track_loading::test::Session;
using track_loading::test::TrackClient;

inline constexpr std::string_view kFakeLibraryWorkerPath = KS_FAKE_LIBRARY_WORKER_PATH;

/// How long a test watches that nothing more starts.
inline constexpr Milliseconds kQuiet{500};

/// How long a test waits for answers: each may need a worker started, under a
/// sanitizer, on a busy machine.
inline constexpr Milliseconds kAnswerWait{30'000};

/// The text of the file at `path`; empty if it can't be read.
inline std::string contents(const std::filesystem::path& path) {
    std::ifstream in{path, std::ios::binary};
    return std::string{std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}};
}

/// A job for ks_fake_library_worker: the file it reads, and the files through
/// which the test watches it and lets it go (fake_library_worker.cpp).
struct FakeJob {
    /// The script: the file to ask for.
    std::filesystem::path file;
    /// Exists once its worker has the job, and holds the worker's process ID.
    std::filesystem::path started;
    /// A held job goes on once this exists.
    std::filesystem::path go;

    /// Its worker's process ID, or nothing if it hasn't started.
    [[nodiscard]] std::optional<pid_t> worker() const {
        std::ifstream in{started};
        pid_t pid = 0;
        if (!(in >> pid) || pid <= 0) {
            return std::nullopt;
        }
        return pid;
    }

    /// True if it starts within 5 s.
    [[nodiscard]] bool starts() const {
        return eventually([this] { return worker().has_value(); });
    }

    /// Lets a held job go on.
    void let_go() const { logs::test::write_file(go, ""); }
};

/// What a fake job does.
struct FakeRead {
    /// "read <title>", "refuse <text>", "crash", "crash-early", "bad-frame",
    /// "bad-read", or "hang".
    std::string end = "read Title";
    /// Waits for FakeJob::let_go() first.
    bool held = false;
    /// Only SIGKILL stops it.
    bool ignore_sigterm = false;
};

/// Writes the fake job `name` in `dir`.
inline FakeJob make_job(const std::filesystem::path& dir, const std::string& name,
                        const FakeRead& fake = {}) {
    FakeJob job{.file = dir / (name + ".job"),
                .started = dir / (name + ".started"),
                .go = dir / (name + ".go")};
    std::string text = "ks-fake-read\nstarted " + job.started.string() + "\n";
    if (fake.held) {
        text += "wait " + job.go.string() + "\n";
    }
    if (fake.ignore_sigterm) {
        text += "ignore-sigterm\n";
    }
    text += "end " + fake.end + "\n";
    logs::test::write_file(job.file, text);
    return job;
}

/// `count` held jobs in `dir`, named `<name>0` and on, which answer with their
/// names as titles once they're let go.
inline std::vector<FakeJob> held_jobs(const std::filesystem::path& dir, const std::string& name,
                                      std::size_t count) {
    std::vector<FakeJob> jobs;
    for (std::size_t i = 0; i < count; ++i) {
        const std::string numbered = name + std::to_string(i);
        jobs.push_back(make_job(dir, numbered, {.end = "read " + numbered, .held = true}));
    }
    return jobs;
}

/// Which of `jobs` have started, by index.
inline std::vector<std::size_t> started(const std::vector<FakeJob>& jobs) {
    std::vector<std::size_t> indices;
    for (std::size_t i = 0; i < jobs.size(); ++i) {
        if (jobs[i].worker()) {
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

/// True if process `pid` is gone within 5 s.
inline bool gone(std::optional<pid_t> pid) {
    return pid && eventually([&] { return !processes::test::exists(*pid); });
}

/// Sends a ReadFile with the descriptor `file`, and returns its request ID.
inline std::uint32_t send_read(TrackClient& client, int file) {
    const std::uint32_t id = client.next_request++;
    const std::array<int, 1> fds{file};
    REQUIRE(processes::test::send(
        client.connection, ipc::Message{.request_id = id, .body = ipc::msg::ReadFile{}}, fds));
    return id;
}

/// Sends a ReadFile for the file at `path`, and returns its request ID.
inline std::uint32_t send_read(TrackClient& client, const std::filesystem::path& path) {
    const ipc::Fd file = decode::test::open_file(path);
    REQUIRE(file.get() >= 0);
    return send_read(client, file.get());
}

/// Sends a ReadFile for each of `jobs`, in order, and returns their request
/// IDs.
inline std::vector<std::uint32_t> send_reads(TrackClient& client,
                                             const std::vector<FakeJob>& jobs) {
    std::vector<std::uint32_t> ids;
    ids.reserve(jobs.size());
    for (const FakeJob& job : jobs) {
        ids.push_back(send_read(client, job.file));
    }
    return ids;
}

/// True once the supervisor has taken everything `client` has sent: a Ping
/// after it is answered. Nothing else may be on its way.
inline bool settled(TrackClient& client) {
    return processes::test::pings(client.connection, client.next_request++);
}

/// The answers a client has had, by request ID.
using Answers = std::map<std::uint32_t, ipc::Message>;

/// Reads `client`'s messages until `count` requests have been answered, or
/// `timeout` passes. Notifications are skipped. Fails the test if a request
/// is answered twice.
inline Answers answers(TrackClient& client, std::size_t count, Milliseconds timeout = kAnswerWait) {
    Answers result;
    static_cast<void>(eventually(
        [&] {
            while (result.size() < count) {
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
                REQUIRE(result.emplace(id, std::move(*message)).second);
            }
            return true;
        },
        timeout));
    return result;
}

/// The answer to request `id` in `all`: what an Error says, as "refused: ",
/// "unavailable: ", "not supported: ", or "error: " and its text; "read: " and
/// the title for a FileRead; "none" if there's no answer; or "other".
inline std::string outcome(const Answers& all, std::uint32_t id) {
    const auto found = all.find(id);
    if (found == all.end()) {
        return "none";
    }
    if (const auto* const read = std::get_if<ipc::msg::FileRead>(&found->second.body)) {
        return "read: " + read->tags.front();
    }
    if (const auto* const error = std::get_if<ipc::msg::Error>(&found->second.body)) {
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
inline std::string next_outcome(TrackClient& client, std::uint32_t id) {
    return outcome(answers(client, 1), id);
}

/// Writes two minutes of silence to `<dir>/<name>`: a track that plays for
/// longer than any test.
inline std::filesystem::path write_silence(const std::filesystem::path& dir,
                                           std::string_view name) {
    constexpr std::size_t kSamples = std::size_t{120} * 44'100;
    const std::vector<std::int16_t> samples(kSamples);
    const std::filesystem::path path = dir / name;
    decode::test::write_wav_s16(path, 44'100, 1, samples);
    return path;
}

} // namespace ks::library_jobs::test
