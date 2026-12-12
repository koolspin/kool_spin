// SPDX-License-Identifier: GPL-3.0-or-later
// Acceptance tests for specs/library-jobs/spec.md: the client library's
// start_read() and next_read() (requirement 16), against kool_spin with
// ks_fake_library_worker.

#include <ks/client/session.h>

#include <ks/ipc/fd.h>
#include <ks/ipc/messages.h>

#include "decode_support.h"
#include "jobs_support.h"
#include <catch2/catch_test_macros.hpp>

#include <csignal>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace {

namespace client = ks::client;
using ks::library_jobs::test::FakeJob;
using ks::library_jobs::test::held_jobs;
using ks::library_jobs::test::kAnswerWait;
using ks::library_jobs::test::kFakeLibraryWorkerPath;
using ks::library_jobs::test::make_job;
using ks::library_jobs::test::Milliseconds;
using ks::library_jobs::test::Session;

/// A connected session, which must succeed.
client::Session connect(const Session& session) {
    client::Result<client::Session> connected = client::Session::connect("tester", session.dir());
    REQUIRE(connected.has_value());
    return std::move(*connected);
}

/// Asks for `job`'s file, which must succeed, and returns the request ID. The
/// test's own descriptor is closed at once.
std::uint32_t start(client::Session& s, const FakeJob& job) {
    const ks::ipc::Fd file = ks::decode::test::open_file(job.file);
    REQUIRE(file.get() >= 0);
    const client::Result<std::uint32_t> id = s.start_read(file.get());
    REQUIRE(id.has_value());
    return id.value_or(0);
}

/// The next answer, which must come.
client::ReadAnswer next(client::Session& s) {
    client::Result<client::ReadAnswer> answer = s.next_read(kAnswerWait);
    CAPTURE(answer ? std::string{} : answer.error().text);
    REQUIRE(answer.has_value());
    return std::move(*answer);
}

/// The title `answer` found, or its Error's text.
std::string title(const client::ReadAnswer& answer) {
    return answer.result ? answer.result->tags.front() : "error: " + answer.result.error().text;
}

/// The kind of error next_read() gives within `timeout`, which it must.
client::ErrorKind next_error(client::Session& s, Milliseconds timeout) {
    const client::Result<client::ReadAnswer> answer = s.next_read(timeout);
    REQUIRE_FALSE(answer.has_value());
    return answer.error().kind;
}

} // namespace

TEST_CASE("Session: reading files", "[client][library-jobs]") {
    Session session{kFakeLibraryWorkerPath, {"--library-workers", "3"}};
    client::Session s = connect(session);

    SECTION("answers in the order they arrive") {
        CHECK(next_error(s, Milliseconds{0}) == client::ErrorKind::InvalidArgument);
        const client::Result<std::uint32_t> bad = s.start_read(-1);
        REQUIRE_FALSE(bad.has_value());
        CHECK(bad.error().kind == client::ErrorKind::InvalidArgument);

        const std::vector<FakeJob> jobs = held_jobs(session.dir(), "job", 3);
        std::vector<std::uint32_t> ids;
        ids.reserve(jobs.size());
        for (const FakeJob& job : jobs) {
            ids.push_back(start(s, job));
        }
        for (const FakeJob& job : jobs) {
            REQUIRE(job.starts());
        }

        // All held: a timeout, and the answers still come.
        CHECK(next_error(s, Milliseconds{100}) == client::ErrorKind::Timeout);
        for (const std::size_t index : {2U, 0U, 1U}) {
            CAPTURE(index);
            jobs[index].let_go();
            const client::ReadAnswer answer = next(s);
            CHECK(answer.request_id == ids[index]);
            CHECK(title(answer) == "job" + std::to_string(index));
        }
        CHECK(next_error(s, Milliseconds{0}) == client::ErrorKind::InvalidArgument);
    }

    SECTION("other requests lose no answer") {
        const std::vector<FakeJob> jobs = held_jobs(session.dir(), "job", 3);
        std::vector<std::uint32_t> ids;
        ids.reserve(jobs.size());
        for (const FakeJob& job : jobs) {
            ids.push_back(start(s, job));
        }
        // The first two are answered one at a time, each with its worker gone
        // before the next request, so that the answers are there to be read
        // while it waits for its own.
        for (const std::size_t index : {1U, 0U}) {
            REQUIRE(jobs[index].starts());
            jobs[index].let_go();
            REQUIRE(ks::library_jobs::test::gone(jobs[index].worker()));
            CHECK(s.ping().has_value());
        }
        const std::filesystem::path track = ks::decode::test::fixture("tone.flac");
        CHECK(s.load_file(0, track.string()).has_value());

        const client::ReadAnswer first = next(s);
        CHECK(first.request_id == ids[1]);
        CHECK(title(first) == "job1");
        const client::ReadAnswer second = next(s);
        CHECK(second.request_id == ids[0]);
        CHECK(title(second) == "job0");
        jobs[2].let_go();
        CHECK(title(next(s)) == "job2");
    }

    SECTION("an Error is an answer") {
        const FakeJob refused = make_job(session.dir(), "refused", {.end = "refuse no thanks"});
        const std::uint32_t id = start(s, refused);
        const client::ReadAnswer answer = next(s);
        CHECK(answer.request_id == id);
        REQUIRE_FALSE(answer.result.has_value());
        CHECK(answer.result.error().code == ks::ipc::ErrorCode::Refused);
        CHECK(answer.result.error().text == "no thanks");
        CHECK(s.connected());
    }

    SECTION("a connection that's lost") {
        const std::vector<FakeJob> jobs = held_jobs(session.dir(), "job", 2);
        static_cast<void>(start(s, jobs[0]));
        static_cast<void>(start(s, jobs[1]));
        REQUIRE(jobs[0].starts());
        jobs[0].let_go();
        // Its answer is sent before its worker is reaped, and this ping
        // reads it.
        REQUIRE(ks::library_jobs::test::gone(jobs[0].worker()));
        REQUIRE(s.ping().has_value());
        session.process().signal(SIGKILL);
        REQUIRE(session.process().wait().has_value());
        CHECK_FALSE(s.ping().has_value());

        // What was received, and then the error.
        CHECK(title(next(s)) == "job0");
        CHECK(next_error(s, Milliseconds{5'000}) == client::ErrorKind::Closed);
        CHECK(next_error(s, Milliseconds{0}) == client::ErrorKind::Closed);
        const ks::ipc::Fd file = ks::decode::test::open_file(jobs[1].file);
        const client::Result<std::uint32_t> late = s.start_read(file.get());
        REQUIRE_FALSE(late.has_value());
        CHECK(late.error().kind == client::ErrorKind::Closed);
    }
}
