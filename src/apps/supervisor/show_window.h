// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// Private to ks::supervisor: `kool_spin --ui` while a session is running
/// (specs/ui-process/spec.md requirement 13).

#include <chrono>
#include <expected>
#include <filesystem>
#include <string>

namespace ks::supervisor {

/// How long the running session has to show its window.
inline constexpr std::chrono::seconds kShowWindowTimeout{45};

/// Asks the supervisor that holds the lock in the runtime directory `dir` for
/// its window, as a client, with `token`, the desktop's permission to bring it
/// to the front, or nothing. Waits while the session is starting. Returns once
/// the window has been shown, or says why it wasn't.
[[nodiscard]] std::expected<void, std::string>
show_running_window(const std::filesystem::path& dir, const std::string& token,
                    std::chrono::milliseconds timeout = kShowWindowTimeout);

} // namespace ks::supervisor
