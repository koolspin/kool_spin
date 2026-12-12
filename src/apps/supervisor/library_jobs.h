// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// Private to ks::supervisor: the decisions behind its library jobs
/// (specs/library-jobs/spec.md), apart from the processes they're about, so
/// that they can be tested without any.

#include <chrono>
#include <cstddef>
#include <cstdint>

namespace ks::supervisor {

/// The most library workers --library-workers' default allows (requirement 5).
inline constexpr std::size_t kMaxDefaultLibraryWorkers = 4;
/// The most time one pass of the supervisor's loop adds to a job's
/// (requirement 9).
inline constexpr std::chrono::seconds kMaxPassTime{1};
/// The most library jobs that get lines in a session's logs (requirement 15).
inline constexpr std::size_t kMaxLoggedLibraryJobs = 1'000;

/// --library-workers' default on a machine with `cores` logical cores online:
/// half of them, from 1 to kMaxDefaultLibraryWorkers. `cores` is what
/// sysconf() returns: -1 if it doesn't know, which gives 1.
[[nodiscard]] std::size_t default_library_workers(long cores) noexcept;

/// What the engine is doing, for library_worker_limit().
enum class EngineActivity : std::uint8_t {
    Stopping,   ///< The supervisor is stopping it.
    Restarting, ///< It ended, and its restart isn't settled.
    Playing,    ///< A deck plays, or the decks' state can't be read.
    Idle,       ///< It runs, and no deck plays.
};

/// How many library workers may run at once, with a pool of `pool`
/// (requirement 6).
[[nodiscard]] std::size_t library_worker_limit(EngineActivity activity, std::size_t pool) noexcept;

/// How long the supervisor's loop has been running, for jobs' timeouts
/// (requirement 9): each pass adds the time since the last one, and at most
/// kMaxPassTime, so that time asleep doesn't count.
class PassClock {
public:
    using TimePoint = std::chrono::steady_clock::time_point;
    using Duration = std::chrono::steady_clock::duration;

    /// Ends a pass at `now`, and returns what it adds. The first adds nothing.
    [[nodiscard]] Duration pass(TimePoint now) noexcept;

private:
    TimePoint last_;
    bool started_ = false;
};

/// Which library jobs may have lines in the logs: the first
/// kMaxLoggedLibraryJobs that ask (requirement 15).
class JobLogLimit {
public:
    enum class Answer : std::uint8_t {
        Log,       ///< Write the line.
        LastWords, ///< Don't, but say, once, that later jobs aren't logged.
        Drop,      ///< Don't.
    };

    /// Asks for a job. `logged` is the job's own flag, false until it has been
    /// allowed a line: every later line of the same job is allowed too.
    [[nodiscard]] Answer ask(bool& logged) noexcept;

private:
    std::size_t jobs_ = 0;
    bool said_ = false;
};

} // namespace ks::supervisor
