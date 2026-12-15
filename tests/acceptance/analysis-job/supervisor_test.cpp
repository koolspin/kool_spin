// SPDX-License-Identifier: GPL-3.0-or-later
// Acceptance tests for specs/analysis-job/spec.md: kool_spin's side of an
// analysis job (requirements 13 and 22 to 25), with ks-worker, or
// ks_fake_analysis_worker, as its worker.

#include <ks/analysis/results.h>
#include <ks/client/analysis.h>
#include <ks/decode/identity.h>
#include <ks/ipc/fd.h>
#include <ks/ipc/messages.h>

#include "analysis_support.h"
#include "jobs_support.h"
#include "processes_support.h"
#include "read_support.h"
#include "restart_support.h"
#include "tracks_support.h"
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <format>
#include <optional>
#include <string>
#include <thread>
#include <variant>
#include <vector>

namespace {

namespace fs = std::filesystem;
namespace msg = ks::ipc::msg;
namespace test = ks::analysis_job::test;
using ks::ipc::kMaxClientLibraryJobs;
using ks::track_loading::test::join;
using ks::track_loading::test::kWorkerPath;
using ks::track_loading::test::Session;
using ks::track_loading::test::TrackClient;
using test::Answers;
using test::FakeJob;
using test::kFakeAnalysisWorkerPath;

/// The outcomes of `ids` in `all`, in order.
std::vector<std::string> outcomes(const Answers& all, const std::vector<std::uint32_t>& ids) {
    std::vector<std::string> result;
    result.reserve(ids.size());
    for (const std::uint32_t id : ids) {
        result.push_back(test::outcome(all, id));
    }
    return result;
}

/// kool_spin's own descriptors, once they stand still; nothing where they
/// can't be counted (macOS).
std::optional<std::size_t> descriptors_of(Session& session) {
    return ks::engine_restart::test::steady_descriptors(session.process().pid());
}

} // namespace

TEST_CASE("Library jobs: analyzing a file", "[supervisor][analysis-job]") {
    const Session session{kWorkerPath};
    TrackClient client = join(session, "analyzer");
    const fs::path path = session.dir() / "clicks.wav";
    test::write_wav(path, test::click_track(126.0, 0.25, 20.0, 44'100));
    const ks::analysis::Analysis expected = test::analyze(test::decoded(path));
    const ks::decode::AudioIdentity identity = ks::read_job::test::identity_of(path);

    const std::uint32_t id = test::send_analysis(client, path);
    Answers all = test::answers(client, 1);
    CAPTURE(test::outcome(all, id), test::contents(session.kool_spin_log()));
    REQUIRE(all.contains(id));
    test::Answer& answer = all.at(id);
    const auto* const analyzed = std::get_if<msg::FileAnalyzed>(&answer.message.body);
    REQUIRE(analyzed != nullptr);
    REQUIRE(answer.fds.size() == 1);
    CHECK(analyzed->analysis == test::summary_of(expected, 44'100, identity));

    const std::expected<ks::analysis::Analysis, std::string> read =
        ks::client::read_analysis(answer.fds.front().get(), analyzed->analysis);
    CAPTURE(read.error_or(""));
    REQUIRE(read.has_value());
    CHECK(*read == expected);
    // And nothing more.
    CHECK(ks::processes::test::pings(client.connection, client.next_request++));
}

TEST_CASE("Library jobs: reads and analyses share the queue", "[supervisor][analysis-job]") {
    const Session session{kFakeAnalysisWorkerPath, {"--library-workers", "2"}};
    TrackClient client = join(session, "both");

    // 8 reads and 8 analyses, alternating, all held.
    std::vector<FakeJob> jobs;
    std::vector<std::uint32_t> ids;
    std::vector<std::string> expected;
    for (std::size_t i = 0; i < kMaxClientLibraryJobs; ++i) {
        const std::string name = "job" + std::to_string(i);
        if (i % 2 == 0) {
            jobs.push_back(
                test::make_job(session.dir(), name, {.end = "read " + name, .held = true}));
            ids.push_back(test::send_read(client, jobs.back().file));
            expected.push_back("read: " + name);
        } else {
            const double bpm = 100.0 + static_cast<double>(i);
            jobs.push_back(test::make_job(session.dir(), name,
                                          {.end = std::format("analyze {}", bpm), .held = true}));
            ids.push_back(test::send_analysis(client, jobs.back().file));
            expected.push_back(std::format("analyzed: {:.2f}", bpm));
        }
    }

    // A 17th of either kind is refused, and the 16 others are kept.
    const FakeJob extra = test::make_job(session.dir(), "extra");
    const std::uint32_t read_17 = test::send_read(client, extra.file);
    CHECK(test::next_outcome(client, read_17).starts_with("unavailable: "));
    const std::uint32_t analysis_17 = test::send_analysis(client, extra.file);
    CHECK(test::next_outcome(client, analysis_17).starts_with("unavailable: "));

    // Two at a time, in the order they were asked for.
    CHECK(test::only_started(jobs, {0, 1}));
    Answers all;
    for (std::size_t i = 0; i < jobs.size(); ++i) {
        jobs.at(i).let_go();
        test::collect(client, i + 1, all);
        // Every job up to i has run, and the next two run now.
        std::vector<std::size_t> expected_started;
        const std::size_t count = std::min(i + 3, jobs.size());
        expected_started.reserve(count);
        for (std::size_t j = 0; j < count; ++j) {
            expected_started.push_back(j);
        }
        CAPTURE(i);
        CHECK(test::only_started(jobs, expected_started));
    }
    CHECK(outcomes(all, ids) == expected);
}

TEST_CASE("Library jobs: an analysis is passed on once its worker has gone",
          "[supervisor][analysis-job]") {
    const Session session{kFakeAnalysisWorkerPath};
    TrackClient client = join(session, "patient");
    const FakeJob job =
        test::make_job(session.dir(), "lingers", {.end = "analyze 128", .linger = true});

    const std::uint32_t id = test::send_analysis(client, job.file);
    // The worker has answered, and lives on.
    REQUIRE(test::eventually([&] { return fs::exists(job.answered); }));
    const std::optional<pid_t> worker = job.worker();
    REQUIRE(worker.has_value());
    if (!worker) {
        return;
    }
    Answers early;
    test::collect(client, 1, early, test::kQuiet);
    CHECK(early.empty());
    CHECK(ks::processes::test::exists(*worker));

    // Once it has gone, the answer comes, with the segment.
    job.let_leave();
    Answers all = test::answers(client, 1);
    CHECK(test::outcome(all, id) == "analyzed: 128.00");
    REQUIRE(all.contains(id));
    CHECK(all.at(id).fds.size() == 1);
    CHECK_FALSE(ks::processes::test::exists(*worker));
}

TEST_CASE("Library jobs: an analysis that fails", "[supervisor][analysis-job]") {
    Session session{kFakeAnalysisWorkerPath,
                    {"--library-workers", "1", "--library-job-timeout", "3000"}};
    TrackClient client = join(session, "failing");
    // The descriptors kool_spin holds with no job running, once a first job
    // has opened ks-worker.log, which it keeps open.
    const test::FakeJob first = test::make_job(session.dir(), "first", {.end = "analyze 98"});
    REQUIRE(test::next_outcome(client, test::send_analysis(client, first.file)) ==
            "analyzed: 98.00");
    const std::optional<std::size_t> baseline = descriptors_of(session);

    struct Case {
        std::string name;
        test::Fake fake;
        std::string outcome;
    };
    for (const Case& one :
         {Case{.name = "crash", .fake = {.end = "crash"}, .outcome = "refused: "},
          Case{.name = "nan", .fake = {.end = "bad-analysis"}, .outcome = "refused: "},
          Case{.name = "hang",
               .fake = {.end = "hang", .ignore_sigterm = true},
               .outcome = "refused: "}}) {
        CAPTURE(one.name);
        const FakeJob failing = test::make_job(session.dir(), one.name, one.fake);
        const FakeJob behind =
            test::make_job(session.dir(), one.name + "-behind", {.end = "analyze 99"});
        const std::uint32_t failing_id = test::send_analysis(client, failing.file);
        const std::uint32_t behind_id = test::send_analysis(client, behind.file);
        const Answers all = test::answers(client, 2);
        CHECK(test::outcome(all, failing_id).starts_with(one.outcome));
        CHECK(test::outcome(all, behind_id) == "analyzed: 99.00");
        const std::optional<pid_t> worker = failing.worker();
        REQUIRE(worker.has_value());
        if (!worker) {
            return;
        }
        CHECK(test::eventually([&] { return !ks::processes::test::exists(*worker); }));
        if (baseline) {
            const std::optional<std::size_t> after = descriptors_of(session);
            CAPTURE(*baseline, after.value_or(0));
            CHECK(after == baseline);
        }
    }
}
