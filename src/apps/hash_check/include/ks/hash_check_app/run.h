// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// Running ks-hash-check (specs/hash-check/spec.md).

#include <ks/hash_check_app/options.h>

#include <ostream>

namespace ks::hash_check_app {

/// The exit statuses (requirement 15).
inline constexpr int kExitClean = 0;
inline constexpr int kExitFound = 1;
inline constexpr int kExitUsage = 2;

/// Runs `invocation`: the report on `out`, usage errors and progress on
/// `err`. Its exit status.
int run(const Invocation& invocation, std::ostream& out, std::ostream& err);

/// main(): parses the arguments and runs them.
int main_entry(int argc, char** argv, std::ostream& out, std::ostream& err);

} // namespace ks::hash_check_app
