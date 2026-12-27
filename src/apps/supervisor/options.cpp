// SPDX-License-Identifier: GPL-3.0-or-later
#include <ks/supervisor/options.h>

#include <charconv>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <format>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace ks::supervisor {

namespace {

/// Sets `field` from the value of `option`, refusing an empty value and a
/// repeated option.
std::expected<void, std::string> set_path(std::optional<std::filesystem::path>& field,
                                          std::string_view option, std::string_view value) {
    if (field) {
        return std::unexpected{std::format("kool_spin: {} given twice", option)};
    }
    if (value.empty()) {
        return std::unexpected{std::format("kool_spin: {} needs a path", option)};
    }
    field = std::filesystem::path{value};
    return {};
}

/// Sets the budget from --track-memory's value: a whole number of MiB from
/// kMinTrackMemoryMib to kMaxTrackMemoryMib (specs/track-loading/spec.md
/// requirement 9).
std::expected<void, std::string> set_track_memory(std::optional<std::uint64_t>& field,
                                                  std::string_view value) {
    if (field) {
        return std::unexpected{std::string{"kool_spin: --track-memory given twice"}};
    }
    std::uint64_t mib = 0;
    const char* const first = std::to_address(value.begin());
    const char* const last = std::to_address(value.end());
    const auto [end, error] = std::from_chars(first, last, mib);
    if (value.empty() || error != std::errc{} || end != last || mib < kMinTrackMemoryMib ||
        mib > kMaxTrackMemoryMib) {
        return std::unexpected{
            std::format("kool_spin: --track-memory takes a whole number of MiB from {} to {}, "
                        "not '{}'",
                        kMinTrackMemoryMib, kMaxTrackMemoryMib, value)};
    }
    field = mib;
    return {};
}

/// Sets `field` from a whole number of milliseconds, 1 to 3,600,000, for
/// --crash-window and --ready-timeout (specs/engine-restart/spec.md
/// requirement "test-only options").
std::expected<void, std::string> set_milliseconds(std::optional<std::uint64_t>& field,
                                                  std::string_view option, std::string_view value) {
    if (field) {
        return std::unexpected{std::format("kool_spin: {} given twice", option)};
    }
    std::uint64_t ms = 0;
    const char* const first = std::to_address(value.begin());
    const char* const last = std::to_address(value.end());
    const auto [end, error] = std::from_chars(first, last, ms);
    if (value.empty() || error != std::errc{} || end != last || ms < 1 || ms > 3'600'000) {
        return std::unexpected{std::format(
            "kool_spin: {} takes a whole number of milliseconds from 1 to 3600000, not '{}'",
            option, value)};
    }
    field = ms;
    return {};
}

/// Sets --journal-stall-after's write number, 1 to 1,000
/// (specs/session-journal/spec.md requirement 31).
std::expected<void, std::string> set_stall(std::optional<std::uint32_t>& field,
                                           std::string_view value) {
    if (field) {
        return std::unexpected{std::string{"kool_spin: --journal-stall-after given twice"}};
    }
    std::uint32_t write = 0;
    const char* const first = std::to_address(value.begin());
    const char* const last = std::to_address(value.end());
    const auto [end, error] = std::from_chars(first, last, write);
    if (value.empty() || error != std::errc{} || end != last || write < 1 || write > 1'000) {
        return std::unexpected{std::format(
            "kool_spin: --journal-stall-after takes a whole number from 1 to 1000, not '{}'",
            value)};
    }
    field = write;
    return {};
}

/// Sets --library-workers' number, 1 to kMaxLibraryWorkers
/// (specs/library-jobs/spec.md requirement 5).
std::expected<void, std::string> set_library_workers(std::optional<std::uint32_t>& field,
                                                     std::string_view value) {
    if (field) {
        return std::unexpected{std::string{"kool_spin: --library-workers given twice"}};
    }
    std::uint32_t workers = 0;
    const char* const first = std::to_address(value.begin());
    const char* const last = std::to_address(value.end());
    const auto [end, error] = std::from_chars(first, last, workers);
    if (value.empty() || error != std::errc{} || end != last || workers < 1 ||
        workers > kMaxLibraryWorkers) {
        return std::unexpected{
            std::format("kool_spin: --library-workers takes a whole number from 1 to {}, not '{}'",
                        kMaxLibraryWorkers, value)};
    }
    field = workers;
    return {};
}

/// Sets --inhibit-command's program, an absolute path, for tests
/// (specs/health-checks/spec.md requirement 23).
std::expected<void, std::string> set_inhibit_command(std::optional<std::filesystem::path>& field,
                                                     std::string_view value) {
    if (field) {
        return std::unexpected{std::string{"kool_spin: --inhibit-command given twice"}};
    }
    if (value.empty() || !value.starts_with('/')) {
        return std::unexpected{
            std::format("kool_spin: --inhibit-command takes an absolute path, not '{}'", value)};
    }
    field = std::filesystem::path{value};
    return {};
}

/// The field a path option sets, or null if `option` isn't one.
std::optional<std::filesystem::path>* path_field(Options& options, std::string_view option) {
    if (option == "--runtime-dir") {
        return &options.runtime_dir;
    }
    if (option == "--state-dir") {
        return &options.state_dir;
    }
    if (option == "--log-dir") {
        return &options.log_dir;
    }
    if (option == "--engine") {
        return &options.engine;
    }
    if (option == "--worker") {
        return &options.worker;
    }
    if (option == "--ui-program") {
        return &options.ui_program;
    }
    return nullptr;
}

/// True if `arg` is an option that takes a value.
bool takes_value(Options& options, std::string_view arg) {
    return path_field(options, arg) != nullptr || arg == "--track-memory" ||
           arg == "--crash-window" || arg == "--ready-timeout" || arg == "--hang-timeout" ||
           arg == "--ping-interval" || arg == "--journal-interval" ||
           arg == "--journal-stall-after" || arg == "--inhibit-command" ||
           arg == "--library-workers" || arg == "--library-job-timeout" ||
           arg == "--ui-hang-timeout" || arg == "--ui-start-timeout";
}

/// Applies `value` to the option `arg`, one of those takes_value() accepts.
std::expected<void, std::string> apply_value(Options& options, std::string_view arg,
                                             std::string_view value) {
    if (std::optional<std::filesystem::path>* const field = path_field(options, arg)) {
        return set_path(*field, arg, value);
    }
    if (arg == "--crash-window") {
        return set_milliseconds(options.crash_window_ms, arg, value);
    }
    if (arg == "--ready-timeout") {
        return set_milliseconds(options.ready_timeout_ms, arg, value);
    }
    if (arg == "--hang-timeout") {
        return set_milliseconds(options.hang_timeout_ms, arg, value);
    }
    if (arg == "--ping-interval") {
        return set_milliseconds(options.ping_interval_ms, arg, value);
    }
    if (arg == "--journal-interval") {
        return set_milliseconds(options.journal_interval_ms, arg, value);
    }
    if (arg == "--journal-stall-after") {
        return set_stall(options.journal_stall_after, value);
    }
    if (arg == "--inhibit-command") {
        return set_inhibit_command(options.inhibit_command, value);
    }
    if (arg == "--library-workers") {
        return set_library_workers(options.library_workers, value);
    }
    if (arg == "--library-job-timeout") {
        return set_milliseconds(options.library_job_timeout_ms, arg, value);
    }
    if (arg == "--ui-hang-timeout") {
        return set_milliseconds(options.ui_hang_timeout_ms, arg, value);
    }
    if (arg == "--ui-start-timeout") {
        return set_milliseconds(options.ui_start_timeout_ms, arg, value);
    }
    return set_track_memory(options.track_memory_mib, value);
}

/// The option `arg` names, if it's one that takes no value; otherwise null.
bool* flag_of(Options& options, std::string_view arg) {
    if (arg == "--recording") {
        return &options.recording;
    }
    if (arg == "--stop-previous") {
        return &options.stop_previous;
    }
    if (arg == "--new-session") {
        return &options.new_session;
    }
    if (arg == "--ui") {
        return &options.ui;
    }
    return nullptr;
}

} // namespace

std::string usage() {
    return "Usage: kool_spin [options] [-- engine options]\n"
           "\n"
           "Starts the engine, ks-engine, and lets clients connect to it and load\n"
           "tracks, which ks-worker decodes. Stops everything with a fade-out on\n"
           "SIGINT (Ctrl-C), SIGTERM, or SIGHUP, or when a client asks.\n"
           "\n"
           "With --ui, it opens the window too: ks-ui, which is restarted if it\n"
           "crashes. While a session is running, kool_spin --ui brings its window to\n"
           "the front, or opens one, and exits.\n"
           "\n"
           "Options:\n"
           "  --ui                  open the window\n"
           "  --runtime-dir <path>  the runtime directory (default: $XDG_RUNTIME_DIR/kool_spin\n"
           "                        on Linux, $TMPDIR/kool_spin on macOS)\n"
           "  --state-dir <path>    the state folder, which holds the session journal, and\n"
           "                        whose locks find an engine from an earlier session\n"
           "                        (default: $XDG_STATE_HOME/kool_spin or\n"
           "                        ~/.local/state/kool_spin on Linux,\n"
           "                        ~/Library/Application Support/kool_spin on macOS; none\n"
           "                        with --runtime-dir)\n"
           "  --log-dir <path>      the folder for each session's log files (default:\n"
           "                        $XDG_STATE_HOME/kool_spin/logs or\n"
           "                        ~/.local/state/kool_spin/logs on Linux,\n"
           "                        ~/Library/Logs/kool_spin on macOS)\n"
           "  --engine <path>       the ks-engine program (default: ks-engine next to\n"
           "                        kool_spin)\n"
           "  --worker <path>       the ks-worker program (default: ks-worker next to\n"
           "                        kool_spin)\n"
           "  --track-memory <MiB>  the memory decoded tracks may use, 1 to 1048576\n"
           "                        (default: half of physical memory)\n"
           "  --library-workers <n> the most files read for the library at once while no\n"
           "                        deck plays, 1 to 16 (default: half the logical cores,\n"
           "                        at most 4); one is while a deck plays\n"
           "  --stop-previous       stop an engine still running from an earlier session,\n"
           "                        without asking\n"
           "  --new-session         start with empty decks, rather than restoring the\n"
           "                        session from the journal\n"
           "  --recording           keep a recording segment of what a paced engine plays,\n"
           "                        for tests (clients get it with OpenRecording)\n"
           "  --crash-window <ms>   for tests: the window in which engine exits count\n"
           "                        together (default: 30000)\n"
           "  --ready-timeout <ms>  for tests: how long a new engine has to send Ready\n"
           "                        (default: 10000)\n"
           "  --hang-timeout <ms>   for tests: how long the engine's heartbeat may stand still\n"
           "                        before the engine is killed (default: 500)\n"
           "  --ping-interval <ms>  for tests: how often the engine is pinged; it is not\n"
           "                        answering after three intervals (default: 1000)\n"
           "  --journal-interval <ms>\n"
           "                        for tests: how often the session journal is brought\n"
           "                        up to date (default: 1000)\n"
           "  --library-job-timeout <ms>\n"
           "                        for tests: how long reading one file for the library\n"
           "                        may take (default: 300000)\n"
           "  --ui-program <path>   for tests: the ks-ui program (default: ks-ui next to\n"
           "                        kool_spin)\n"
           "  --ui-hang-timeout <ms>\n"
           "                        for tests: how long the window may take to answer before\n"
           "                        ks-ui is killed (default: 10000)\n"
           "  --ui-start-timeout <ms>\n"
           "                        for tests: how long ks-ui may take to connect before it\n"
           "                        is killed (default: 30000)\n"
           "  --help                print this text and exit\n"
           "\n"
           "Everything after -- goes to ks-engine: --backend, --device, --rate,\n"
           "--channels, and --period (see ks-engine --help).\n"
           "\n"
           "Exit codes: 0 stopped cleanly, 1 couldn't start or open the window, 2 usage\n"
           "error, 3 the engine kept failing or didn't stop.\n";
}

namespace {

/// Takes everything after "--", for ks-engine.
void take_engine_args(Options& options, std::span<const std::string_view> args) {
    if (!args.empty()) {
        options.session_options.emplace_back("the engine's options");
    }
    for (const std::string_view arg : args) {
        options.engine_args.emplace_back(arg);
    }
}

} // namespace

std::expected<Options, std::string> parse_options(std::span<const std::string_view> args) {
    Options options;
    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::string_view arg = args[i];
        if (arg == "-h" || arg == "--help") {
            options.help = true;
            return options;
        }
        if (arg == "--") {
            take_engine_args(options, args.subspan(i + 1));
            return options;
        }
        if (arg != "--ui" && arg != "--runtime-dir") {
            options.session_options.emplace_back(arg);
        }
        if (bool* const flag = flag_of(options, arg)) {
            if (*flag) {
                return std::unexpected{std::format("kool_spin: {} given twice", arg)};
            }
            *flag = true;
            continue;
        }
        if (!takes_value(options, arg)) {
            return std::unexpected{std::format("kool_spin: unexpected argument '{}'", arg)};
        }
        if (i + 1 >= args.size()) {
            return std::unexpected{std::format("kool_spin: {} needs a value", arg)};
        }
        const std::expected<void, std::string> set = apply_value(options, arg, args[++i]);
        if (!set) {
            return std::unexpected{set.error()};
        }
    }
    return options;
}

} // namespace ks::supervisor
