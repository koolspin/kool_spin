// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// ks-library's work: opening the library, doing one command, and reporting
/// (specs/library-core/spec.md requirements 4, 5, and 20 to 27).

#include <ks/library_app/options.h>

#include <iosfwd>

namespace ks::library_app {

/// Exit statuses (requirement 26).
inline constexpr int kExitOk = 0;
inline constexpr int kExitFailed = 1;
inline constexpr int kExitUsage = 2;

/// Runs `invocation`: results to `out`, everything else to `err`. Returns
/// the exit status.
[[nodiscard]] int run(const Invocation& invocation, std::ostream& out, std::ostream& err);

/// The whole program: parses `argc` and `argv`, reports usage errors to
/// `err`, and runs.
[[nodiscard]] int main_entry(int argc, const char* const* argv, std::ostream& out,
                             std::ostream& err);

} // namespace ks::library_app
