// SPDX-License-Identifier: GPL-3.0-or-later
// Hardware tests: tests that check how fast something is, on the reference
// machines (docs/process.md, "Timing: CI and the hardware tier"). A shared CI
// runner measures itself as much as the code, so these tests run only when
// tools/hardware.sh runs them, which sets KS_HARDWARE=1. Everywhere else,
// CI and build loops included, they skip themselves, whatever ctest's
// filters. Each one is tagged [hardware], which is also its CTest label.

#pragma once

#include <catch2/catch_test_macros.hpp>

#include <cstdlib>
#include <iostream>
#include <string_view>

namespace ks::test {

/// True in a build with a sanitizer. Its overhead makes any timing
/// meaningless.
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

/// True when tools/hardware.sh runs this test, with KS_HARDWARE=1, in a build
/// without a sanitizer.
inline bool hardware_run() {
    // NOLINTNEXTLINE(concurrency-mt-unsafe): read before the test starts a thread
    const char* value = std::getenv("KS_HARDWARE");
    return !kSanitized && value != nullptr && std::string_view{value} == "1";
}

/// The first line of every [hardware] test: skips it unless tools/hardware.sh
/// runs it. Catch2's SKIP throws, so it skips the test from here.
inline void hardware_test_only() {
    if (!hardware_run()) {
        SKIP("a [hardware] test: it runs only through tools/hardware.sh");
    }
}

/// Prints a measurement for tools/hardware.sh to record: one line,
/// `hardware: <name>: <value> <unit> (limit <limit> <unit>)`. `name` has no
/// colon. The test still checks the limit itself.
inline void report_measurement(std::string_view name, double value, std::string_view unit,
                               double limit) {
    std::cout << "hardware: " << name << ": " << value << ' ' << unit << " (limit " << limit << ' '
              << unit << ")\n"
              << std::flush;
}

} // namespace ks::test
