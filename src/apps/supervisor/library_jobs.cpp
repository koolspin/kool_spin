// SPDX-License-Identifier: GPL-3.0-or-later
#include "library_jobs.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <utility>

namespace ks::supervisor {

std::size_t default_library_workers(long cores) noexcept {
    const auto half = static_cast<std::size_t>(std::max(cores, 0L) / 2);
    return std::clamp<std::size_t>(half, 1, kMaxDefaultLibraryWorkers);
}

std::size_t library_worker_limit(EngineActivity activity, std::size_t pool) noexcept {
    switch (activity) {
    case EngineActivity::Stopping:
    case EngineActivity::Restarting:
        return 0;
    case EngineActivity::Playing:
        return std::min<std::size_t>(pool, 1);
    case EngineActivity::Idle:
        break;
    }
    return pool;
}

PassClock::Duration PassClock::pass(TimePoint now) noexcept {
    const TimePoint last = std::exchange(last_, now);
    if (!std::exchange(started_, true)) {
        return Duration::zero();
    }
    return std::clamp<Duration>(now - last, Duration::zero(), kMaxPassTime);
}

JobLogLimit::Answer JobLogLimit::ask(bool& logged) noexcept {
    if (logged) {
        return Answer::Log;
    }
    if (jobs_ < kMaxLoggedLibraryJobs) {
        ++jobs_;
        logged = true;
        return Answer::Log;
    }
    return std::exchange(said_, true) ? Answer::Drop : Answer::LastWords;
}

} // namespace ks::supervisor
