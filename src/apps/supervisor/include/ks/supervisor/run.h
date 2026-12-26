// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// The supervisor: it starts the engine, welcomes clients, loads tracks
/// through decode workers, and stops everything with a fade-out
/// (specs/processes/spec.md requirements 15 to 22; specs/track-loading/spec.md
/// requirements 9 to 20).

#include <ks/supervisor/options.h>

#include <chrono>
#include <cstddef>
#include <expected>
#include <filesystem>
#include <ostream>
#include <system_error>

namespace ks::supervisor {

/// How long the engine has to send Ready after it starts (requirement 15).
inline constexpr std::chrono::seconds kEngineReadyTimeout{10};
/// How long the engine has to exit after it's asked to stop (requirements 19
/// and 21).
inline constexpr std::chrono::seconds kEngineStopTimeout{2};
/// How long the supervisor keeps sending what's queued for clients after the
/// engine has stopped (requirement 19).
inline constexpr std::chrono::seconds kClientFlushTimeout{1};
/// The most client connections open at once (requirement 18).
inline constexpr std::size_t kMaxConnections = 16;
/// The longest the supervisor goes without reading the engine's log ring
/// (specs/logs/spec.md requirement 14), or a worker's
/// (specs/track-loading/spec.md requirement 14).
inline constexpr std::chrono::milliseconds kLogDrainInterval{100};
/// The most ks-worker processes running at once (specs/track-loading/spec.md
/// requirement 11).
inline constexpr std::size_t kMaxWorkers = 4;
/// How long the supervisor waits for its workers to exit after SIGTERM, when
/// it exits other than by stopping (requirement 18).
inline constexpr std::chrono::seconds kWorkerStopTimeout{1};

/// The most ReadFiles waiting for their answers, from all clients together
/// (specs/library-jobs/spec.md requirement 1). One client's limit is
/// ipc::kMaxClientLibraryJobs.
inline constexpr std::size_t kMaxLibraryJobs = 64;
/// How long a library job may run (requirement 9).
inline constexpr std::chrono::minutes kLibraryJobTimeout{5};
/// How long an analysis job may run before its worker is killed and its file
/// refused (specs/analysis-job/spec.md requirement 24): it decodes the whole
/// file, at nice 10, perhaps four at once. --library-job-timeout replaces it
/// too.
inline constexpr std::chrono::minutes kAnalysisJobTimeout{20};

/// Hang detection (specs/hang-detection/spec.md): the engine is killed when
/// its heartbeat hasn't changed for kHangTimeout, which the supervisor checks
/// every kHeartbeatPoll (a fifth of the timeout, at least 10 ms). It pings
/// the engine every kEnginePingInterval, and the engine is unresponsive when
/// a ping has waited kEnginePingLimitIntervals intervals.
inline constexpr std::chrono::milliseconds kHangTimeout{500};
inline constexpr std::chrono::milliseconds kHeartbeatPoll{100};
/// How long an engine that has sent Ready has to make its heartbeat non-zero.
inline constexpr std::chrono::milliseconds kHeartbeatStartGrace{5'000};
inline constexpr std::chrono::milliseconds kEnginePingInterval{1'000};
inline constexpr std::uint32_t kEnginePingLimitIntervals = 3;

/// The most tracks a restarted engine is given
/// (specs/engine-restart/spec.md requirement 4).
inline constexpr std::size_t kRestartTracks = 16;
/// The window in which engine exits count together, and the exit in it that
/// makes a clean restart; the next gives up (requirement 11).
inline constexpr std::chrono::seconds kCrashLoopWindow{30};
inline constexpr std::size_t kCleanRestartExit = 3;

/// The UI (specs/ui-process/spec.md requirements 7 to 10): how often it's
/// pinged, how long it has to answer, how long it has to attach once it has
/// started or lost its connection, and which end in the crash-loop window is
/// the last.
inline constexpr std::chrono::milliseconds kUiPingInterval{1'000};
inline constexpr std::chrono::milliseconds kUiHangTimeout{10'000};
inline constexpr std::chrono::milliseconds kUiStartTimeout{30'000};
inline constexpr std::size_t kLastUiExit = 3;

/// `ks-engine` in the directory that holds this process's executable: the
/// default for --engine (requirement 13).
[[nodiscard]] std::expected<std::filesystem::path, std::error_code> default_engine_path();

/// `ks-worker` in the directory that holds this process's executable: the
/// default for --worker (specs/track-loading/spec.md requirement 9).
[[nodiscard]] std::expected<std::filesystem::path, std::error_code> default_worker_path();

/// `ks-ui` in the directory that holds this process's executable: what `--ui`
/// starts (specs/ui-process/spec.md requirement 6).
[[nodiscard]] std::expected<std::filesystem::path, std::error_code> default_ui_path();

/// Does what `options` asks: prints the usage for --help, and otherwise runs
/// the supervisor until it stops. Installs handlers for SIGCHLD, SIGINT,
/// SIGTERM, and SIGHUP, so call it once, from main(). Writes the usage to
/// `out`, and reports to `err`. Returns the exit status (requirement 14).
[[nodiscard]] int run(const Options& options, std::ostream& out, std::ostream& err);

} // namespace ks::supervisor
