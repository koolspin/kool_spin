// SPDX-License-Identifier: GPL-3.0-or-later
// Wall-clock tests: tests whose checks depend on a thread keeping up with real
// time, to within tens of milliseconds. A busy machine can preempt a thread
// for that long and make such a check fail for real, so these tests run their
// scenario again rather than failing at once (docs/process.md, "Tests that run
// processes"). Each one is tagged [wall-clock], which is also its CTest label.

#pragma once

#include <iterator>
#include <sstream>
#include <string>
#include <type_traits>
#include <vector>

namespace ks::test {

/// True in a build with a sanitizer. Its overhead can make code too slow to
/// keep up with real time, so such a build checks what a wall-clock test does
/// but not how fast.
inline constexpr bool kSanitized =
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
    true;
#elifdef __has_feature
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer) ||                         \
    __has_feature(realtime_sanitizer)
    true;
#else
    false;
#endif
#else
    false;
#endif

/// How many times a wall-clock test runs its scenario at most.
inline constexpr int kWallClockTries = 5;

/// The text of `parts`, written one after another to a stream.
template <typename... Parts>
std::string concat(const Parts&... parts) {
    std::ostringstream out;
    const auto write = [&out](const auto& part) {
        // A string literal, through a pointer to its first character.
        if constexpr (std::is_array_v<std::remove_cvref_t<decltype(part)>>) {
            out << std::data(part);
        } else {
            out << part;
        }
    };
    (write(parts), ...);
    return out.str();
}

/// What the tries of a wall-clock test found.
struct WallClock {
    /// Whether a try passed its wall-clock checks, or the build has a
    /// sanitizer.
    bool on_time = false;
    /// For each try that didn't: "try <n>: " and what it missed.
    std::vector<std::string> late;
};

/// Runs `attempt(try_number)`, numbered from 1, until a try is on time. Each
/// try sets everything up afresh, and checks with CHECK and REQUIRE everything
/// that doesn't depend on the clock, so that holds in every try. It returns
/// an empty string if its wall-clock checks passed, or else what missed and by
/// how much.
///
/// Without a sanitizer, it tries up to kWallClockTries times. With one, it
/// tries once and counts that as on time, whatever it returned.
template <typename Attempt>
WallClock on_time_in_one_try(Attempt attempt) {
    WallClock result;
    for (int number = 1; number <= kWallClockTries; ++number) {
        const std::string missed = attempt(number);
        if (missed.empty()) {
            result.on_time = true;
            return result;
        }
        result.late.push_back(concat("try ", number, ": ", missed));
        if (kSanitized) {
            result.on_time = true;
            return result;
        }
    }
    return result;
}

} // namespace ks::test
