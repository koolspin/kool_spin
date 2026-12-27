// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// kool_spin's command line and exit statuses (specs/processes/spec.md
/// requirements 13 and 14; specs/track-loading/spec.md requirement 9).

#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ks::supervisor {

/// The exit statuses (requirement 14).
inline constexpr int kExitOk = 0;
/// It couldn't start.
inline constexpr int kExitStartFailed = 1;
inline constexpr int kExitUsageError = 2;
/// The engine ended unexpectedly, or didn't stop when asked.
inline constexpr int kExitEngineFailed = 3;

/// The smallest and largest track memory budgets --track-memory takes, in MiB.
inline constexpr std::uint64_t kMinTrackMemoryMib = 1;
inline constexpr std::uint64_t kMaxTrackMemoryMib = 1'048'576;

/// The most library workers --library-workers takes
/// (specs/library-jobs/spec.md requirement 5).
inline constexpr std::uint32_t kMaxLibraryWorkers = 16;

/// kool_spin's command line, parsed. Options not given are empty.
struct Options {
    std::optional<std::filesystem::path> runtime_dir;
    /// `--state-dir` (specs/state-folder/spec.md requirements 2 and 10).
    std::optional<std::filesystem::path> state_dir;
    /// The folder that holds the session folders (specs/logs/spec.md
    /// requirement 9).
    std::optional<std::filesystem::path> log_dir;
    /// The ks-engine executable.
    std::optional<std::filesystem::path> engine;
    /// The ks-worker executable.
    std::optional<std::filesystem::path> worker;
    /// The track memory budget, in MiB: kMinTrackMemoryMib to
    /// kMaxTrackMemoryMib.
    std::optional<std::uint64_t> track_memory_mib;
    /// `--recording`: create a recording segment and pass it to every engine
    /// (specs/engine-restart/spec.md requirement 14).
    bool recording = false;
    /// `--crash-window <ms>` and `--ready-timeout <ms>`: replace
    /// kCrashLoopWindow and kEngineReadyTimeout, for tests. 1 to 3,600,000.
    std::optional<std::uint64_t> crash_window_ms;
    std::optional<std::uint64_t> ready_timeout_ms;
    /// `--hang-timeout <ms>` and `--ping-interval <ms>`: replace
    /// kHangTimeout and kEnginePingInterval, for tests
    /// (specs/hang-detection/spec.md requirement 14). 1 to 3,600,000.
    std::optional<std::uint64_t> hang_timeout_ms;
    std::optional<std::uint64_t> ping_interval_ms;
    /// `--stop-previous`: stop an engine from an earlier session without
    /// asking (specs/supervisor-crash/spec.md requirement 5).
    bool stop_previous = false;
    /// `--new-session`: don't restore the session from the journal
    /// (specs/session-journal/spec.md requirement 30).
    bool new_session = false;
    /// `--journal-interval <ms>`: how often the session is recorded, 1 to
    /// 3,600,000 (specs/session-journal/spec.md requirements 9 and 30).
    std::optional<std::uint64_t> journal_interval_ms;
    /// `--journal-stall-after <n>`, for tests only: the journal's writer
    /// stalls on its nth write, 1 to 1,000 (requirement 31).
    std::optional<std::uint32_t> journal_stall_after;
    /// `--inhibit-command <path>`, for tests only: an absolute path, run in
    /// place of systemd-inhibit or caffeinate, with the same arguments
    /// (specs/health-checks/spec.md requirement 23).
    std::optional<std::filesystem::path> inhibit_command;
    /// `--library-workers <n>`: the most library workers that run at once
    /// while no deck plays, 1 to kMaxLibraryWorkers (specs/library-jobs/spec.md
    /// requirement 5).
    std::optional<std::uint32_t> library_workers;
    /// `--library-job-timeout <ms>`: replaces kLibraryJobTimeout and
    /// kAnalysisJobTimeout, for tests (requirement 9;
    /// specs/analysis-job/spec.md requirement 24). 1 to 3,600,000.
    std::optional<std::uint64_t> library_job_timeout_ms;
    /// `--ui`: start ks-ui, and restart it if it ends; or, while a session is
    /// running, bring its window to the front (specs/ui-process/spec.md
    /// requirements 5 and 13).
    bool ui = false;
    /// `--ui-program <path>`: the ks-ui executable, for tests (requirement 6).
    std::optional<std::filesystem::path> ui_program;
    /// `--ui-hang-timeout <ms>` and `--ui-start-timeout <ms>`: replace
    /// kUiHangTimeout and kUiStartTimeout, for tests (requirement 9). 1 to
    /// 3,600,000.
    std::optional<std::uint64_t> ui_hang_timeout_ms;
    std::optional<std::uint64_t> ui_start_timeout_ms;
    /// The options given that only a new session uses: all but --ui and
    /// --runtime-dir. Another kool_spin --ui says that they had no effect
    /// (requirement 13).
    std::vector<std::string> session_options;
    /// Everything after "--", for ks-engine, unchecked.
    std::vector<std::string> engine_args;
    bool help = false;
};

/// The usage text that --help and usage errors print. Its first line is
/// "Usage: kool_spin [options] [-- engine options]".
[[nodiscard]] std::string usage();

/// Parses kool_spin's arguments, not including argv[0]. Parsing stops at
/// --help, which sets `help`, and at "--", after which every argument goes to
/// `engine_args`. On a usage error, returns a one-line message starting
/// "kool_spin: ".
[[nodiscard]] std::expected<Options, std::string>
parse_options(std::span<const std::string_view> args);

} // namespace ks::supervisor
