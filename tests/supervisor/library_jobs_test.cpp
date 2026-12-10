// SPDX-License-Identifier: GPL-3.0-or-later
// The decisions behind the supervisor's library jobs (specs/library-jobs/
// spec.md requirements 5, 6, 9, and 15).

#include "library_jobs.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <cstddef>

namespace {

using ks::supervisor::default_library_workers;
using ks::supervisor::EngineActivity;
using ks::supervisor::JobLogLimit;
using ks::supervisor::kMaxLoggedLibraryJobs;
using ks::supervisor::library_worker_limit;
using ks::supervisor::PassClock;
using namespace std::chrono_literals;

} // namespace

TEST_CASE("Library jobs: the default pool is half the cores up to 4", "[supervisor]") {
    for (long cores = 1; cores <= 64; ++cores) {
        CAPTURE(cores);
        const auto expected = static_cast<std::size_t>(std::clamp(cores / 2, 1L, 4L));
        CHECK(default_library_workers(cores) == expected);
    }
    CHECK(default_library_workers(0) == 1);
    CHECK(default_library_workers(-1) == 1);
}

TEST_CASE("Library jobs: how many workers may run", "[supervisor]") {
    for (const std::size_t pool : {1U, 3U, 16U}) {
        CAPTURE(pool);
        CHECK(library_worker_limit(EngineActivity::Stopping, pool) == 0);
        CHECK(library_worker_limit(EngineActivity::Restarting, pool) == 0);
        CHECK(library_worker_limit(EngineActivity::Playing, pool) == 1);
        CHECK(library_worker_limit(EngineActivity::Idle, pool) == pool);
    }
}

TEST_CASE("Library jobs: a pass adds at most a second", "[supervisor]") {
    PassClock clock;
    PassClock::TimePoint now{100h};
    CHECK(clock.pass(now) == 0s);
    now += 100ms;
    CHECK(clock.pass(now) == 100ms);
    now += 1s;
    CHECK(clock.pass(now) == 1s);
    // Eight hours asleep.
    now += 8h;
    CHECK(clock.pass(now) == 1s);
    now += 5ms;
    CHECK(clock.pass(now) == 5ms);
    CHECK(clock.pass(now) == 0s);
}

TEST_CASE("Library jobs: the first 1000 that fail are logged", "[supervisor]") {
    JobLogLimit limit;
    bool first = false;
    CHECK(limit.ask(first) == JobLogLimit::Answer::Log);
    CHECK(first);
    for (std::size_t i = 1; i < kMaxLoggedLibraryJobs; ++i) {
        bool logged = false;
        // Two lines of one job count once.
        REQUIRE(limit.ask(logged) == JobLogLimit::Answer::Log);
        REQUIRE(limit.ask(logged) == JobLogLimit::Answer::Log);
    }
    bool late = false;
    CHECK(limit.ask(late) == JobLogLimit::Answer::LastWords);
    CHECK_FALSE(late);
    CHECK(limit.ask(late) == JobLogLimit::Answer::Drop);
    bool later = false;
    CHECK(limit.ask(later) == JobLogLimit::Answer::Drop);
    // One that had a line before may have more.
    CHECK(limit.ask(first) == JobLogLimit::Answer::Log);
}
