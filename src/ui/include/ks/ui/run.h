// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// ks-ui's work: its command line, and the window until it's closed
/// (specs/qt-build/spec.md requirements 11 to 14).

#include <iosfwd>

namespace ks::ui {

/// Exit statuses.
inline constexpr int kExitOk = 0;
inline constexpr int kExitFailed = 1;
inline constexpr int kExitUsage = 2;

/// The whole program. Qt takes its own options, such as `-platform`, out of
/// `argc` and `argv`, so both must outlive the call. `--help` goes to `out`,
/// and everything else to `err`: usage errors, why the window couldn't open,
/// and one line at its first frame. Returns the exit status once the window
/// is closed. Call it on the main thread, without a QCoreApplication.
[[nodiscard]] int main_entry(int& argc, char** argv, std::ostream& out, std::ostream& err);

} // namespace ks::ui
