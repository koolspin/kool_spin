// SPDX-License-Identifier: GPL-3.0-or-later
#include <ks/supervisor/run.h>

#include <ks/ipc/analysis_segment.h>
#include <ks/ipc/command.h>
#include <ks/ipc/connection.h>
#include <ks/ipc/fd.h>
#include <ks/ipc/fd_passing.h>
#include <ks/ipc/frame.h>
#include <ks/ipc/listener.h>
#include <ks/ipc/log.h>
#include <ks/ipc/messages.h>
#include <ks/ipc/recording.h>
#include <ks/ipc/region.h>
#include <ks/ipc/runtime_dir.h>
#include <ks/ipc/segment.h>
#include <ks/ipc/seqlock.h>
#include <ks/ipc/state.h>
#include <ks/ipc/state_dir.h>
#include <ks/ipc/track_segment.h>
#include <ks/supervisor/journal.h>
#include <ks/supervisor/log_dir.h>
#include <ks/supervisor/log_file.h>
#include <ks/supervisor/options.h>
#include <ks/supervisor/orphan.h>
#include <ks/supervisor/spawn.h>

#include "journal_writer.h"
#include "library_jobs.h"
#include "show_window.h"
#include <fcntl.h>
#include <poll.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include <csignal>

#ifdef __APPLE__
#include <mach-o/dyld.h>
#include <sys/syslimits.h>
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <deque>
#include <expected>
#include <filesystem>
#include <format>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <ostream>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <tuple>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace ks::supervisor {

namespace {

using Clock = std::chrono::steady_clock;

// ---- Signals, through a self-pipe (requirement 16) -----------------------------

/// The signals the supervisor handles.
constexpr std::array<int, 4> kHandledSignals{SIGCHLD, SIGINT, SIGTERM, SIGHUP};

/// The write end of the self-pipe. A signal handler can reach only a global.
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables): see above
std::atomic<int> signal_pipe{-1};
static_assert(std::atomic<int>::is_always_lock_free, "a signal handler reads it");

extern "C" void on_signal(int signal) {
    const int saved = errno;
    const auto byte = static_cast<unsigned char>(signal);
    static_cast<void>(::write(signal_pipe.load(std::memory_order_relaxed), &byte, 1));
    errno = saved;
}

/// Sets O_NONBLOCK and FD_CLOEXEC on `fd`. False if either fails.
bool set_nonblocking_cloexec(int fd) noexcept {
    // NOLINTBEGIN(cppcoreguidelines-pro-type-vararg): fcntl() is variadic
    const int status = ::fcntl(fd, F_GETFL);
    const int flags = ::fcntl(fd, F_GETFD);
    return status != -1 && flags != -1 && ::fcntl(fd, F_SETFL, status | O_NONBLOCK) != -1 &&
           ::fcntl(fd, F_SETFD, flags | FD_CLOEXEC) != -1;
    // NOLINTEND(cppcoreguidelines-pro-type-vararg)
}

/// A self-pipe that handlers for some signals write the signal's number to.
class SignalPipe {
public:
    /// Creates the pipe and installs handlers for `signals`.
    static std::expected<SignalPipe, std::error_code> install(std::span<const int> signals) {
        std::array<int, 2> ends{-1, -1};
        if (::pipe(ends.data()) != 0) {
            return std::unexpected{std::error_code{errno, std::system_category()}};
        }
        SignalPipe pipe{ipc::Fd{ends[0]}, ipc::Fd{ends[1]}};
        if (!set_nonblocking_cloexec(ends[0]) || !set_nonblocking_cloexec(ends[1])) {
            return std::unexpected{std::error_code{errno, std::system_category()}};
        }
        signal_pipe.store(ends[1], std::memory_order_relaxed);
        for (const int signal : signals) {
            struct sigaction action{};
            // NOLINTNEXTLINE(cppcoreguidelines-pro-type-union-access): sigaction's handler is a
            // union member
            action.sa_handler = &on_signal;
            sigemptyset(&action.sa_mask);
            action.sa_flags = signal == SIGCHLD ? SA_NOCLDSTOP : 0;
            if (::sigaction(signal, &action, nullptr) != 0) {
                return std::unexpected{std::error_code{errno, std::system_category()}};
            }
        }
        return pipe;
    }

    [[nodiscard]] int read_end() const noexcept { return read_.get(); }

    /// The signals that have arrived since the last call, in order.
    [[nodiscard]] std::vector<int> take() const {
        std::vector<int> signals;
        std::array<unsigned char, 64> bytes{};
        for (;;) {
            const ssize_t got = ::read(read_.get(), bytes.data(), bytes.size());
            if (got <= 0) {
                if (got == -1 && errno == EINTR) {
                    continue;
                }
                return signals;
            }
            for (const unsigned char byte : std::span{bytes}.first(static_cast<std::size_t>(got))) {
                signals.push_back(byte);
            }
        }
    }

private:
    SignalPipe(ipc::Fd read, ipc::Fd write) noexcept
        : read_{std::move(read)}, write_{std::move(write)} {}

    ipc::Fd read_;
    ipc::Fd write_;
};

/// Changes whether this thread takes the handled signals while it lives, then
/// restores the thread's mask. `How` is SIG_BLOCK or SIG_UNBLOCK.
template <int How>
class SignalMask {
public:
    SignalMask() noexcept {
        sigset_t handled{};
        static_cast<void>(sigemptyset(&handled));
        for (const int signal : kHandledSignals) {
            static_cast<void>(sigaddset(&handled, signal));
        }
        changed_ = ::pthread_sigmask(How, &handled, &previous_) == 0;
    }

    SignalMask(const SignalMask&) = delete;
    SignalMask& operator=(const SignalMask&) = delete;
    SignalMask(SignalMask&&) = delete;
    SignalMask& operator=(SignalMask&&) = delete;

    ~SignalMask() {
        if (changed_) {
            static_cast<void>(::pthread_sigmask(SIG_SETMASK, &previous_, nullptr));
        }
    }

private:
    sigset_t previous_{};
    bool changed_ = false;
};

/// The supervisor's thread blocks the handled signals from when it installs
/// their handlers, except while it waits in step()'s poll(). One that arrives
/// in between is handled as the next wait begins: its handler writes to the
/// self-pipe, so poll() returns at once.
///
/// The shared-memory primitives and crc32() are KS_NONBLOCKING, so
/// RealtimeSanitizer counts a signal handler that interrupts one as real-time
/// code, and on_signal()'s write() as a violation, though the supervisor
/// isn't real-time. Blocked like this, no handler can interrupt one, wherever
/// it's called.
using SignalsBlocked = SignalMask<SIG_BLOCK>;
using SignalsLetIn = SignalMask<SIG_UNBLOCK>;

// ---- Small helpers ----------------------------------------------------------

/// How a process ended, from its wait status, for a report.
std::string how_it_ended(int status) {
    if (WIFEXITED(status)) {
        return std::format("exited with status {}", WEXITSTATUS(status));
    }
    if (WIFSIGNALED(status)) {
        return std::format("was killed by signal {}", WTERMSIG(status));
    }
    return "ended";
}

/// The milliseconds from now until `deadline`, rounded up, for poll(); -1 for
/// no deadline.
int poll_timeout(std::optional<Clock::time_point> deadline) {
    if (!deadline) {
        return -1;
    }
    const auto left = std::chrono::ceil<std::chrono::milliseconds>(*deadline - Clock::now());
    return static_cast<int>(std::clamp<std::int64_t>(left.count(), 0, 60'000));
}

/// std::chrono::steady_clock now, in nanoseconds: a log line's time.
std::uint64_t steady_now_ns() {
    const auto since =
        std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now().time_since_epoch());
    return static_cast<std::uint64_t>(since.count());
}

/// `text`, cut to at most `size` bytes at the start of a UTF-8 character.
std::string clipped(std::string text, std::size_t size) {
    if (text.size() <= size) {
        return text;
    }
    std::size_t end = size;
    // Back up over continuation bytes, to the start of the character cut.
    while (end > 0 && (static_cast<unsigned char>(text[end]) & 0xC0U) == 0x80U) {
        --end;
    }
    text.resize(end);
    return text;
}

/// An Error message, with its text cut to the most an Error carries.
ipc::Message error_message(std::uint32_t request_id, ipc::ErrorCode code, std::string text) {
    return ipc::Message{
        .request_id = request_id,
        .body = ipc::msg::Error{.code = code,
                                .text = clipped(std::move(text), ipc::kMaxErrorTextSize)}};
}

/// Bytes in a MiB.
constexpr std::uint64_t kMib = std::uint64_t{1'024} * 1'024;

/// `bytes` in MiB, rounded up.
std::uint64_t mib_up(std::uint64_t bytes) {
    return (bytes + kMib - 1) / kMib;
}

/// True if `path` is a regular file that this process may execute.
bool is_executable_file(const std::filesystem::path& path) {
    struct stat status{};
    return ::stat(path.c_str(), &status) == 0 && S_ISREG(status.st_mode) &&
           ::access(path.c_str(), X_OK) == 0;
}

/// True if `fd` is open for reading, and not for writing. Asks about the
/// descriptor, not its file (specs/library-jobs/spec.md requirement 2).
bool is_read_only(int fd) noexcept {
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg): fcntl() is variadic
    const int flags = ::fcntl(fd, F_GETFL);
#ifdef O_PATH
    // Such a descriptor says O_RDONLY, but reads nothing.
    if (flags != -1 && (flags & O_PATH) != 0) {
        return false;
    }
#endif
    return flags != -1 && (flags & O_ACCMODE) == O_RDONLY;
}

/// The path of the file open as `fd`, for a report, as the system knows it
/// without asking the file system; empty if it knows none.
std::string path_of(int fd) {
#ifdef __APPLE__
    std::array<char, PATH_MAX> path{};
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg): fcntl() is variadic
    if (::fcntl(fd, F_GETPATH, path.data()) == -1) {
        return {};
    }
    const std::string text{path.data()};
#else
    std::error_code error;
    const std::string text =
        std::filesystem::read_symlink(std::format("/proc/self/fd/{}", fd), error).string();
    if (error) {
        return {};
    }
#endif
    // A pipe or a socket has a name that isn't a path.
    return text.starts_with('/') ? text : std::string{};
}

/// A pipe whose ends are both close-on-exec, or nothing if it can't be made.
std::optional<std::pair<ipc::Fd, ipc::Fd>> cloexec_pipe() noexcept {
    std::array<int, 2> ends{-1, -1};
    if (::pipe(ends.data()) != 0) {
        return std::nullopt;
    }
    std::pair<ipc::Fd, ipc::Fd> pipe{ipc::Fd{ends[0]}, ipc::Fd{ends[1]}};
    // NOLINTBEGIN(cppcoreguidelines-pro-type-vararg): fcntl() is variadic
    if (::fcntl(pipe.first.get(), F_SETFD, FD_CLOEXEC) == -1 ||
        ::fcntl(pipe.second.get(), F_SETFD, FD_CLOEXEC) == -1) {
        return std::nullopt;
    }
    // NOLINTEND(cppcoreguidelines-pro-type-vararg)
    return pipe;
}

#ifndef __APPLE__
/// The first executable file named `name` in a folder on PATH.
std::optional<std::filesystem::path> find_on_path(std::string_view name) {
    const char* const path = std::getenv("PATH"); // NOLINT(concurrency-mt-unsafe): read only
    if (path == nullptr) {
        return std::nullopt;
    }
    const std::string_view folders{path};
    std::size_t start = 0;
    while (start <= folders.size()) {
        const std::size_t end = std::min(folders.find(':', start), folders.size());
        const std::string_view folder = folders.substr(start, end - start);
        // An empty entry, or a relative one, would depend on the working
        // folder: skipped.
        if (folder.starts_with('/')) {
            std::filesystem::path candidate = std::filesystem::path{folder} / name;
            if (is_executable_file(candidate)) {
                return candidate;
            }
        }
        start = end + 1;
    }
    return std::nullopt;
}
#endif

/// The first line of `text`, without surrounding white space, at most 200
/// bytes: the start of a tool's standard error, for a warning.
std::string first_line(std::string_view text) {
    constexpr std::size_t kMaxSize = 200;
    const std::size_t begin = text.find_first_not_of(" \t\r\n");
    if (begin == std::string_view::npos) {
        return {};
    }
    text.remove_prefix(begin);
    text = text.substr(0, text.find('\n'));
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t' || text.back() == '\r')) {
        text.remove_suffix(1);
    }
    return std::string{text.substr(0, kMaxSize)};
}

/// A Wait that waits.
void sleep_for(std::chrono::milliseconds time) {
    std::this_thread::sleep_for(time);
}

/// Opens `path` for reading as a track's file (specs/track-loading/spec.md
/// requirement 11): with O_NONBLOCK, so that a FIFO can't block the poll
/// loop, and only if it's a regular file. Says why not, without the path:
/// the client knows it.
std::expected<ipc::Fd, std::string> open_track_file(const std::string& path) {
    int fd = -1;
    for (;;) {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg): open() is variadic
        fd = ::open(path.c_str(), O_RDONLY | O_NONBLOCK | O_NOCTTY | O_CLOEXEC);
        if (fd != -1 || errno != EINTR) {
            break;
        }
    }
    if (fd == -1) {
        return std::unexpected{std::format(
            "can't open the file: {}", std::error_code{errno, std::system_category()}.message())};
    }
    ipc::Fd file{fd};
    struct stat status{};
    if (::fstat(fd, &status) != 0) {
        return std::unexpected{
            std::format("can't read the file's status: {}",
                        std::error_code{errno, std::system_category()}.message())};
    }
    if (!S_ISREG(status.st_mode)) {
        return std::unexpected{std::string{"it isn't a regular file"}};
    }
    return file;
}

/// The size and modification time, in nanoseconds since the Unix epoch, of
/// the open file `fd`, as a journal entry holds them; zeros if they can't be
/// read (specs/session-journal/spec.md requirement 9).
std::pair<std::uint64_t, std::int64_t> file_facts(int fd) {
    struct stat status{};
    if (::fstat(fd, &status) != 0) {
        return {0, 0};
    }
#ifdef __APPLE__
    const timespec modified = status.st_mtimespec;
#else
    const timespec modified = status.st_mtim;
#endif
    return {static_cast<std::uint64_t>(status.st_size),
            (std::int64_t{modified.tv_sec} * 1'000'000'000) + modified.tv_nsec};
}

// ---- The supervisor -----------------------------------------------------------

/// What the supervisor is doing.
enum class Phase : std::uint8_t {
    Restoring,   ///< Restoring the session from the journal; no engine yet.
    Starting,    ///< Waiting for Ready.
    Running,     ///< Listening for clients.
    Stopping,    ///< Asked the engine to stop; waiting for it to exit.
    Terminating, ///< Sent the engine SIGTERM after its connection failed.
};

/// A client's command ring, once the engine has attached it
/// (specs/client-rings/spec.md requirement 10).
struct Ring {
    std::uint32_t slot = 0;
    /// The supervisor's own descriptor of the segment.
    ipc::Fd segment;
};

/// One client's connection.
struct Client {
    ipc::Connection connection;
    /// Tells clients apart for answers that come later, from the engine.
    std::uint64_t id = 0;
    bool welcomed = false;
    std::string name;
    /// The request IDs of its Stops, to answer with Done.
    std::vector<std::uint32_t> stops;
    /// Its ring, once attached.
    std::unique_ptr<Ring> ring;
    /// An Attach for its ring is waiting for the engine's answer.
    bool opening = false;
    /// The DeckFiles it was last sent, if it has asked for them
    /// (specs/ui-process/spec.md requirement 4).
    std::optional<ipc::msg::DeckFiles> files;
    /// Set once it's to be closed.
    bool dropped = false;
};

/// An Attach sent to the engine, waiting for its answer
/// (specs/client-rings/spec.md requirement 10).
struct PendingAttach {
    std::uint32_t request = 0;        ///< The Attach's request ID.
    std::uint64_t client = 0;         ///< Client::id.
    std::uint32_t client_request = 0; ///< The client's OpenRing's request ID.
    std::uint32_t slot = 0;           ///< The slot the Attach asked for.
    /// The ring is attached again to a restarted engine: the client has it
    /// already, and the segment stays in Client::ring (specs/engine-restart/
    /// spec.md requirement 2).
    bool reattach = false;
    ipc::Fd segment;
};

/// A Detach sent to the engine, waiting for its answer. The supervisor keeps
/// its descriptor of the segment until then (requirement 11).
struct PendingDetach {
    std::uint32_t request = 0; ///< The Detach's request ID.
    std::uint32_t slot = 0;
    ipc::Fd segment;
};

/// An UnloadDeck sent to the engine, waiting for its answer
/// (specs/ks-play/spec.md requirement 5).
struct PendingUnload {
    std::uint32_t request = 0;        ///< The UnloadDeck's request ID.
    std::uint64_t client = 0;         ///< Client::id.
    std::uint32_t client_request = 0; ///< The client's UnloadDeck's request ID.
    std::uint32_t deck = 0;
    /// The newest track there was: what the engine unloads isn't newer.
    std::uint64_t last_track = 0;
};

/// Where the engine has got with a load's track (specs/track-loading/spec.md
/// requirements 12 and 17).
enum class EngineHold : std::uint8_t {
    None,    ///< It hasn't been sent the track.
    Waiting, ///< A LoadTrack waits for its answer.
    Holds,   ///< It has the track.
    Done,    ///< It refused the track, or released it.
};

/// Keeping the machine awake (specs/health-checks/spec.md requirements 22 and
/// 25): how long after the last deck is unloaded the machine may sleep; how
/// long after a failure the inhibitor is tried again; and how long it must
/// run, after a warning, to count as working again.
constexpr std::chrono::seconds kAwakeGrace{5};
constexpr std::chrono::seconds kInhibitorRetry{30};
constexpr std::chrono::seconds kInhibitorSettle{1};
/// The most of an inhibitor's standard error kept for its warning.
constexpr std::size_t kInhibitorErrorSize = 1'024;
/// The tool that blocks sleep, as warnings name it.
#ifdef __APPLE__
constexpr std::string_view kInhibitorName = "caffeinate";
#else
constexpr std::string_view kInhibitorName = "systemd-inhibit";
#endif

/// What start() returns when another supervisor's window was shown, so there's
/// nothing to run (specs/ui-process/spec.md requirement 13). No exit status is
/// negative.
constexpr int kWindowShown = -1;

/// The request IDs the supervisor gives a worker's Probe and Decode.
constexpr std::uint32_t kProbeRequest = 1;
constexpr std::uint32_t kDecodeRequest = 2;

/// And those of a library worker's Ping, and its ReadFile or Analyze
/// (specs/library-jobs/spec.md requirement 8).
constexpr std::uint32_t kLibraryPingRequest = 1;
constexpr std::uint32_t kJobRequest = 2;

/// What a worker's line says once its log ring can't be read.
constexpr std::string_view kCorruptWorkerLog =
    "ks-worker's log ring is corrupt; it won't be read again";

/// A ks-worker process, for a load or for a library job.
struct WorkerProcess {
    /// Its process ID until it's reaped, then 0.
    pid_t worker_pid = 0;
    /// Its connection; null once closed.
    std::unique_ptr<ipc::Connection> worker;
    /// Its log segment, the supervisor's mapping of it, and the reader of its
    /// ring, until it has been reaped.
    ipc::Fd log_segment;
    std::unique_ptr<ipc::Region> log_region;
    std::unique_ptr<ipc::LogReader> log_reader;
};

/// One LoadFile, from its worker starting until the supervisor closes its
/// track's segment (specs/track-loading/spec.md requirements 11 to 17).
struct Load : WorkerProcess {
    std::uint64_t track_id = 0;
    /// The deck's index, from 0.
    std::uint32_t deck = 0;
    std::string path;
    /// The client that asked (Client::id), its name for reports, and its
    /// LoadFile's request ID.
    std::uint64_t client = 0;
    std::string client_name;
    std::uint32_t client_request = 0;
    /// The file's size, and its modification time in nanoseconds since the
    /// Unix epoch, when the supervisor opened it (specs/session-journal/
    /// spec.md requirement 9).
    std::uint64_t file_size = 0;
    std::int64_t file_modified = 0;
    /// Restored from the session journal, for no client: the first engine
    /// gets its track with --track (specs/session-journal/spec.md
    /// requirement 19).
    bool restored = false;
    /// The client has had its answer, or been refused.
    bool answered = false;
    /// The client has had its FileLoaded.
    bool file_loaded = false;
    /// How decoding ended, once it has, and whether the client has been
    /// told (specs/ks-play/spec.md requirement 8).
    std::optional<ipc::msg::DecodeEnded> ended;
    bool notified = false;

    /// What the worker probed, once it has.
    std::optional<ipc::msg::Probed> probed;
    bool decode_sent = false;
    /// Decoding has ended: Decoded came, or the track's header is complete.
    bool decode_ended = false;

    /// The track segment, and the supervisor's read-write mapping of it,
    /// once created.
    ipc::Fd segment;
    std::unique_ptr<ipc::Region> mapping;
    /// What the track counts against the budget, in bytes (requirement 16).
    std::uint64_t reserved = 0;
    EngineHold engine = EngineHold::None;
    /// The LoadTrack's request ID, while the engine's answer is awaited.
    std::uint32_t engine_request = 0;
    /// The engine has unloaded its deck since, and may not have released the
    /// track yet (specs/ui-process/spec.md requirement 4).
    bool unloaded = false;

    /// True once nothing more can happen to it: its worker has been reaped,
    /// and the engine doesn't hold its track or owe an answer about it.
    [[nodiscard]] bool over() const noexcept {
        return worker_pid == 0 && engine != EngineHold::Waiting && engine != EngineHold::Holds;
    }
};

/// One ReadFile or AnalyzeFile from a client, from when it's queued until its
/// worker has been reaped (specs/library-jobs/spec.md,
/// specs/analysis-job/spec.md).
struct LibraryJob : WorkerProcess {
    /// An analysis, not a read.
    bool analysis = false;
    /// An analysis's segment, from when its worker is started until the job
    /// is over.
    ipc::Fd segment;
    /// An analysis's valid Analyzed, kept until its worker has been reaped,
    /// so that nothing writes the segment while the client reads it
    /// (specs/analysis-job/spec.md requirement 13).
    std::optional<ipc::msg::Analysis> analyzed;
    /// Its number, from 1, for reports.
    std::uint64_t number = 0;
    /// The client that asked (Client::id), its name for reports, and its
    /// request's ID.
    std::uint64_t client = 0;
    std::string client_name;
    std::uint32_t client_request = 0;
    /// The file, until it has been sent to the worker, and its path for
    /// reports, if the system knows it.
    ipc::Fd file;
    std::string path;
    /// The client has had its answer, or has gone.
    bool answered = false;
    /// The worker's Pong has come: it runs, and goes on to the file.
    bool ponged = false;
    /// It has been sent SIGKILL.
    bool killed = false;
    /// It has had a line in a log (requirement 15).
    bool logged = false;
    /// How long it has run, as PassClock counts (requirement 9).
    Clock::duration ran{0};
};

/// A client's ShowUi, until the UI has shown its window
/// (specs/ui-process/spec.md requirement 13).
struct PendingShow {
    std::uint64_t client = 0;         ///< Client::id.
    std::uint32_t client_request = 0; ///< The ShowUi's request ID.
    std::string token;
    /// The request ID it was passed on to the UI with; 0 while none is
    /// attached.
    std::uint32_t request = 0;
};

class Supervisor {
public:
    Supervisor(const Options& options, std::ostream& err) : options_{&options}, err_{&err} {}

    int run() {
        int status = start();
        if (status == kWindowShown) {
            return kExitOk;
        }
        while (status == kExitOk) {
            if (const std::optional<int> done = step()) {
                status = *done;
                break;
            }
        }
        // No worker outlives the supervisor (specs/track-loading/spec.md
        // requirement 18). After a clean stop, none is left by now.
        stop_workers(Clock::now() + kWorkerStopTimeout);
        stop_ui();
        stop_inhibitor();
        finish_journal();
        return status;
    }

private:
    /// Every report goes through here (specs/logs/spec.md requirements 13
    /// and 15): to kool_spin.log, and, for a warning or an error, to standard
    /// error too. Without a log file, every line goes to standard error.
    ///
    /// A kool_spin.log that fails is reported once, on standard error, and
    /// every later line goes there instead (requirement 13).
    ///
    /// An `echo`ed line goes to standard error whatever its level.
    void report(ipc::LogLevel level, std::string_view line, bool echo = false) {
        bool in_file = false;
        if (log_ && !log_->error()) {
            static_cast<void>(log_->write(steady_now_ns(), level, line));
            if (const std::optional<std::error_code> failed = log_->error()) {
                *err_ << "kool_spin: "
                      << std::format("kool_spin.log failed: {}; log lines go to standard error",
                                     failed->message())
                      << '\n';
            } else {
                in_file = true;
            }
        }
        if (!in_file || level != ipc::LogLevel::Info || echo) {
            *err_ << "kool_spin: " << line << '\n' << std::flush;
        }
    }
    void info(std::string_view line) { report(ipc::LogLevel::Info, line); }
    void warning(std::string_view line) { report(ipc::LogLevel::Warning, line); }
    void error(std::string_view line) { report(ipc::LogLevel::Error, line); }

    /// Requirement 15, steps 1 to 5. Returns kExitOk, or reports and returns
    /// kExitStartFailed.
    int start();
    /// Looks for an engine from an earlier session, and decides whether to
    /// stop it (specs/supervisor-crash/spec.md requirements 6 to 10): sets
    /// previous_engine_ if so. Returns kExitOk, or reports and returns
    /// kExitStartFailed.
    int check_previous_engine();
    /// Chooses and opens the state folder, and takes its lock if it can: only
    /// another supervisor holding it fails the launch. Sets state_dir_ and
    /// lock_dirs_ (specs/state-folder/spec.md requirements 2 to 8). Returns
    /// kExitOk, or reports and returns kExitStartFailed.
    int lock_state_dir();
    /// An engine from an earlier session, and the folder whose lock it holds.
    struct Previous {
        Orphan orphan;
        std::filesystem::path dir;
    };
    /// Looks for one in each of lock_dirs_: the first whose process ID is
    /// known, or else one whose isn't (requirement 12). Reports, and returns
    /// kExitStartFailed, if the runtime directory's lock can't be checked.
    std::expected<std::optional<Previous>, int> find_previous();
    /// Warns on standard error, and in the log, once it's open.
    void early_warning(std::string line) {
        warning(line);
        if (!log_) {
            early_warnings_.push_back(std::move(line));
        }
    }
    /// Stops previous_engine_, if it's set (requirements 11 and 12). Returns
    /// kExitOk, or reports and returns kExitStartFailed.
    int stop_previous_engine();
    /// Starts ks-engine as at launch, or `clean` as requirement 11 of
    /// specs/engine-restart/spec.md says: sets engine_pid_, engine_, and the
    /// Ready deadline. Says why not.
    std::expected<void, std::string> spawn_engine(bool clean);
    /// The engine process has ended, or been killed, while a session was
    /// running: answers what waited for it, counts the exit, and starts the
    /// next engine, or gives up (requirements 2, 8, and 11). Returns the exit
    /// status if the supervisor must exit.
    std::optional<int> engine_gone();
    /// Answers every request still waiting for the engine that has gone
    /// (requirement 8).
    void answer_waiting_requests();
    /// Zero-fills the engine-state segment past its header (requirement 11).
    void wipe_state();
    /// Sends an Attach for every client's ring, to the engine that has just
    /// said Ready (requirement 2).
    void reattach_rings();
    /// Ends the restart once no reattach waits for an answer.
    void settle_restart();
    /// The lowest client slot nothing holds, if one is free.
    [[nodiscard]] std::optional<std::uint32_t> free_slot() const;
    /// Handles a client's OpenRecording (requirement 17).
    void open_recording(Client& client, std::uint32_t id);
    [[nodiscard]] std::chrono::milliseconds ready_timeout() const {
        return options_->ready_timeout_ms ? std::chrono::milliseconds{*options_->ready_timeout_ms}
                                          : std::chrono::milliseconds{kEngineReadyTimeout};
    }
    [[nodiscard]] std::chrono::milliseconds crash_window() const {
        return options_->crash_window_ms ? std::chrono::milliseconds{*options_->crash_window_ms}
                                         : std::chrono::milliseconds{kCrashLoopWindow};
    }
    [[nodiscard]] std::chrono::milliseconds hang_timeout() const {
        return options_->hang_timeout_ms ? std::chrono::milliseconds{*options_->hang_timeout_ms}
                                         : kHangTimeout;
    }
    /// A fifth of the hang timeout, at least 10 ms (requirement 14).
    [[nodiscard]] std::chrono::milliseconds heartbeat_poll() const {
        return options_->hang_timeout_ms
                   ? std::max(std::chrono::milliseconds{10}, hang_timeout() / 5)
                   : kHeartbeatPoll;
    }
    [[nodiscard]] std::chrono::milliseconds ping_interval() const {
        return options_->ping_interval_ms ? std::chrono::milliseconds{*options_->ping_interval_ms}
                                          : kEnginePingInterval;
    }
    /// Watching the engine for hangs (specs/hang-detection/spec.md): starts
    /// at its Ready, and stops when it ends.
    void start_watch();
    void stop_watch() noexcept;
    /// One pass of the watch: pings, the heartbeat, and a kill if either
    /// calls for one.
    void watch_engine();
    /// The engine's status, and whether any deck plays, from the state
    /// segment. Nothing / true if they can't be read.
    [[nodiscard]] std::optional<ipc::EngineStatus> read_status();
    [[nodiscard]] bool any_deck_playing() const;
    /// Handles a Pong with request ID `id`.
    void pong(std::uint32_t id);
    /// Reports `why` and sends the engine SIGKILL. The kill is reaped, and
    /// the engine restarted, as for any exit.
    void kill_hung_engine(std::string_view why);
    /// True once begin_stop() has run.
    [[nodiscard]] bool stopping() const {
        return phase_ == Phase::Stopping || phase_ == Phase::Terminating;
    }
    /// Answers `id` with Unavailable "ks-engine is restarting" and returns
    /// true if a restart is under way (requirement 9).
    bool refuse_while_restarting(Client& client, std::uint32_t id);

    // ---- The session journal (specs/session-journal/spec.md) ----

    /// Starts the journal's writer, if the state folder is locked
    /// (requirement 8).
    void start_journal();
    [[nodiscard]] std::chrono::milliseconds journal_interval() const {
        return options_->journal_interval_ms
                   ? std::chrono::milliseconds{*options_->journal_interval_ms}
                   : kJournalInterval;
    }
    [[nodiscard]] std::filesystem::path journal_file() const { return state_dir_ / kJournalName; }
    /// Records the session, if it's time to (requirement 9), and hands the
    /// writer what changed (requirement 10). `last` is the last write, after
    /// the engine has exited (requirement 14).
    void record_journal(bool last = false);
    /// Deck `block`'s entry: its track's file, if the supervisor loaded it,
    /// and the deck's values, as a journal may hold them (requirement 9).
    [[nodiscard]] std::optional<JournalEntry> journal_entry(const ipc::DeckState& block) const;
    /// The engine's state, mapped read-only once; null if it can't be.
    [[nodiscard]] ipc::EngineState* engine_state();
    /// Reports what the writer's last write did (requirement 13).
    void check_journal();
    /// The last write, and the wait for it (requirement 14).
    void finish_journal();

    // ---- Restoring the session (specs/session-journal/spec.md) ----

    /// Reads the journal, and starts restoring the session from it, or, with
    /// nothing to restore, starts the engine (requirements 17 to 19). Returns
    /// kExitOk, or reports and returns kExitStartFailed.
    int begin_restore();
    /// Starts the engine as at any launch, with nothing restored. Returns
    /// kExitOk, or reports and returns kExitStartFailed.
    int start_without_session();
    /// The journal to restore, if there's a state folder and a journal that
    /// parse() accepts. Reports one that's refused, and keeps it as
    /// kRejectedJournalName (requirement 18).
    std::optional<Journal> read_session_journal();
    /// Opens deck `deck`'s file and starts its worker (requirement 19).
    void restore_entry(std::size_t deck);
    /// Handles a restored load's Probed (requirements 19 and 23).
    void restore_probed(Load& load, const ipc::msg::Probed& probed);
    /// Gives up on deck `deck`'s entry, says why, and carries it
    /// (requirements 22 and 24).
    void give_up(std::size_t deck, std::string_view why);
    /// The same for `load`, if its deck is still being restored.
    void give_up(const Load& load, std::string_view why);
    /// Once no entry is being probed, finishes restoring. Returns the exit
    /// status if the supervisor must exit.
    std::optional<int> settle_restore();
    /// Writes the resume slot and starts the engine with the restored tracks
    /// (requirements 25 and 26). Returns the exit status if the engine can't
    /// be started.
    std::optional<int> finish_restore();
    /// The load of track `track_id`, or null.
    [[nodiscard]] Load* find_load(std::uint64_t track_id);
    /// Writes `slot` to its resume slot, by its generation, through a seqlock
    /// writer. False if the segment can't be mapped.
    bool write_resume_slot(const ipc::ResumeState& slot);
    /// True if the first engine of a launch that restored a session has
    /// failed, and may be started clean instead (requirement 27).
    [[nodiscard]] bool may_start_clean() const {
        return restored_session_ && !started_clean_ && !had_ready_ && !stopping();
    }
    /// Says that the engine `how` with the restored session, carries the
    /// restored entries, and starts one clean. Returns the exit status if it
    /// can't be started.
    std::optional<int> start_clean(std::string_view how);

    /// Reads the session's clock, and creates the log folder, the session
    /// folder, and kool_spin.log (specs/logs/spec.md requirement 12). If one
    /// can't be created, warns once, and the supervisor runs without log
    /// files (requirement 13).
    void open_logs();
    /// Creates ks-engine.log in the session folder, if there is one.
    void open_engine_log();

    /// Writes every record in the engine's log ring to ks-engine.log, and
    /// what was dropped, until the ring is empty (specs/logs/spec.md
    /// requirement 14). Reads at most a ring's worth, so an engine that
    /// writes without pause can't hold up the poll loop.
    void drain_engine_log();
    /// One of the engine's records, in ks-engine.log or on standard error.
    void engine_line(const ipc::LogRecord& record);
    /// A line of the supervisor's own about the engine's log, in
    /// ks-engine.log or on standard error.
    void engine_note(ipc::LogLevel level, std::string_view text);
    /// True if ks-engine.log is there and hasn't failed.
    [[nodiscard]] bool engine_file() const { return engine_log_ && !engine_log_->error(); }
    /// After a write to ks-engine.log: reports it, once, if it has just
    /// failed. Returns whether it still works.
    bool engine_file_ok();

    /// How long the poll loop may wait, in milliseconds; -1 for no limit.
    [[nodiscard]] int poll_wait() const;
    /// One pass of the poll loop. Returns the exit status once the
    /// supervisor is done.
    std::optional<int> step();

    std::optional<int> handle_signals();
    std::optional<int> engine_exited(int status);
    /// While starting, takes a Ready that the engine sent before it ended,
    /// and closes its connection (specs/engine-restart/spec.md requirement 1).
    void take_last_ready();
    void handle_engine(short events);
    void handle_engine_message(const ipc::Message& message);
    /// Handles the engine's TrackLoaded, DeckUnloaded, and TrackReleased.
    /// Returns false for any other message.
    bool handle_engine_track_message(const ipc::Message& message);
    void engine_failed(std::string_view why);
    void send_to_engine(const ipc::Message& message, std::span<const int> fds = {});
    /// A request ID for a request to the engine; never 0.
    std::uint32_t next_request();
    /// The client with Client::id `id`, or null if it has gone or been
    /// dropped.
    Client* find_client(std::uint64_t id);
    /// Handles a client's OpenRing (client-rings requirement 10).
    void open_ring(Client& client, std::uint32_t id);
    /// Handles the engine's answers to Attach and Detach. Each returns false
    /// if `id` answers no such request.
    bool ring_attached(std::uint32_t id, std::uint32_t slot);
    bool ring_detached(std::uint32_t id);
    bool attach_refused(std::uint32_t id, const ipc::msg::Error& error);
    bool detach_refused(std::uint32_t id, const ipc::msg::Error& error);
    /// Asks the engine to detach the ring in `slot` (requirement 11).
    void detach_ring(std::uint32_t slot, ipc::Fd segment);
    void accept_clients();
    void handle_client(Client& client, short events);
    void handle_client_message(Client& client, const ipc::Message& message,
                               std::vector<ipc::Fd>& fds);
    void send_to_client(Client& client, const ipc::Message& message, std::span<const int> fds = {});
    void refuse_and_drop(Client& client, std::uint32_t request_id, std::string why);
    /// Drops `client`, and reports it at `level`: info for a client that
    /// closed its connection, and a warning for anything else.
    void drop(Client& client, std::string_view why, ipc::LogLevel level = ipc::LogLevel::Warning);
    void begin_stop(std::string_view why);
    std::optional<int> deadline_passed();
    void kill_engine();
    void flush_clients();

    // ---- Loading tracks (specs/track-loading/spec.md) ----

    /// Works out the worker's path and the budget, and checks the worker
    /// (requirement 10). Returns kExitOk, or reports and returns
    /// kExitStartFailed.
    int prepare_loading();
    /// Handles a client's LoadFile (requirement 11).
    void load_file(Client& client, std::uint32_t id, const ipc::msg::LoadFile& request);
    /// Creates the worker's log segment and socket, and starts ks-worker, with
    /// --library if `library`. Says why not.
    std::expected<void, std::string> start_worker(WorkerProcess& worker, bool library = false);
    /// Answers `load`'s client with an Error, unless it has been answered,
    /// and reports the refusal.
    void refuse_load(Load& load, ipc::ErrorCode code, const std::string& why);
    /// Handles what a worker sent, as handle_client() does a client's.
    void handle_worker(Load& load, short events);
    void handle_worker_message(Load& load, const ipc::Message& message);
    /// Handles a worker's Probed (requirement 12).
    void probed(Load& load, const ipc::msg::Probed& probed);
    /// Why create_track() couldn't: the code to answer a client with.
    struct TrackRefusal {
        ipc::ErrorCode code;
        std::string why;
    };
    /// Checks the budget for `load`'s track, and creates and maps its segment
    /// (requirement 16).
    std::expected<void, TrackRefusal> create_track(Load& load, const ipc::msg::Probed& probed);
    /// Handles a worker's Decoded.
    void decoded(Load& load, const ipc::msg::Decoded& decoded);
    /// Records how `load`'s decoding ended (specs/ks-play/spec.md
    /// requirement 8) and tells its client if it can be told.
    void decoding_ended(Load& load, std::uint64_t frames, ipc::TrackStatus status);
    /// Sends `load`'s client its DecodeEnded, once it has had FileLoaded,
    /// and decoding has ended, and not before or twice.
    void notify_decode_ended(Load& load);
    /// Handles a client's UnloadDeck (specs/ks-play/spec.md requirement 5),
    /// and the engine's answers to the UnloadDecks it sent.
    void unload_deck(Client& client, std::uint32_t id, const ipc::msg::UnloadDeck& request);
    bool deck_unloaded(std::uint32_t id);
    bool unload_refused(std::uint32_t id, const ipc::msg::Error& error);
    void send_to_worker(Load& load, const ipc::Message& message, std::span<const int> fds = {});
    /// Closes a worker's connection, saying why at `level` if `why` isn't
    /// empty, and sends it SIGTERM if `stop`.
    void close_worker(Load& load, std::string_view why = {}, bool stop = false);
    /// Sends `worker` `signal`, if it's running.
    static void signal_worker(const WorkerProcess& worker, int signal);
    /// The engine's answers about tracks. Each returns false if it answers
    /// nothing the supervisor sent, or names no track it holds.
    bool track_loaded(std::uint32_t id);
    bool load_track_refused(std::uint32_t id, const ipc::msg::Error& error);
    bool track_released(std::uint64_t track_id);
    /// Reaps every worker that has ended (requirement 15).
    void reap_workers();
    void worker_ended(Load& load, int status);
    /// Finishes a track whose worker ended partway (requirement 15).
    void finish_track(Load& load, std::string_view how);
    /// Reads every running worker's log ring, as the engine's.
    void drain_worker_logs();
    void drain_worker_log(Load& load);
    /// Writes one line of a worker's.
    using LineWriter =
        std::function<void(ipc::LogLevel level, std::uint64_t time, std::string_view text)>;
    /// Reads `worker`'s log ring, and gives `write` each line, with `prefix`
    /// before its text. True if it has just found the ring corrupt.
    static bool drain_log_ring(WorkerProcess& worker, std::string_view prefix,
                               const LineWriter& write);
    /// Closes the log segment of a worker that has been reaped.
    static void close_worker_log(WorkerProcess& worker) noexcept;
    /// Reaps `worker` if it has ended: its wait status, or nothing.
    static std::optional<int> reap(const WorkerProcess& worker);
    /// Kills `worker` with SIGKILL, and reaps it: its wait status.
    static int kill_and_reap(const WorkerProcess& worker);
    /// One of a worker's lines, in ks-worker.log or on standard error
    /// (requirement 19).
    void worker_line(ipc::LogLevel level, std::uint64_t time, std::string_view text);
    /// Creates ks-worker.log, the first time a worker starts, if there are
    /// log files.
    void open_worker_log();
    /// Stops every running worker: SIGTERM, then SIGKILL for any still
    /// running at `deadline`. Reaps them all (requirement 18).
    void stop_workers(Clock::time_point deadline);
    /// How many workers run for loads, and how many for library jobs.
    [[nodiscard]] std::size_t running_workers() const;
    [[nodiscard]] std::size_t running_library_workers() const;

    // ---- Library jobs (specs/library-jobs/spec.md) ----

    /// How long `job` may run (specs/library-jobs/spec.md requirement 9;
    /// specs/analysis-job/spec.md requirement 24).
    [[nodiscard]] Clock::duration library_job_timeout(const LibraryJob& job) const {
        if (options_->library_job_timeout_ms) {
            return Clock::duration{std::chrono::milliseconds{*options_->library_job_timeout_ms}};
        }
        return job.analysis ? Clock::duration{kAnalysisJobTimeout}
                            : Clock::duration{kLibraryJobTimeout};
    }
    /// Handles a client's ReadFile, or AnalyzeFile if `analysis`
    /// (requirement 1; specs/analysis-job/spec.md requirement 22).
    void read_file(Client& client, std::uint32_t id, std::vector<ipc::Fd>& fds, bool analysis);
    /// Once a step: times the running jobs, starts queued ones, and reports
    /// once none is left (requirements 6, 9, and 13).
    void run_library_jobs();
    void time_library_jobs();
    /// How many library workers may run now.
    [[nodiscard]] std::size_t library_limit() const;
    /// Starts `job`'s worker and sends it the file, or answers that it can't
    /// (requirement 8). True if it's running.
    bool start_library_job(LibraryJob& job);
    /// Adds each library worker with an open connection to `polled`, and
    /// returns their jobs, in the same order.
    std::vector<LibraryJob*> poll_library_workers(std::vector<pollfd>& polled) const;
    /// Handles what poll() found for them.
    void handle_library_workers(std::span<LibraryJob* const> jobs, std::span<const pollfd> polled);
    /// Handles what a library worker sent (requirement 9).
    void handle_library_worker(LibraryJob& job, short events);
    void handle_library_message(LibraryJob& job, const ipc::Message& message);
    static void send_to_library_worker(LibraryJob& job, const ipc::Message& message,
                                       std::span<const int> fds = {});
    /// Writes what's queued for a library worker, as far as it can be.
    static void flush_library_worker(LibraryJob& job);
    void library_worker_ended(LibraryJob& job, int status);
    /// Answers `job`'s client with `body`, a FileRead or an Error, unless it
    /// has been answered, counts it, and closes the worker's connection: each
    /// job has one answer (requirement 3).
    template <typename Body>
    void answer_library_job(LibraryJob& job, Body body);
    /// Answers `job` with an Error, and reports it (requirement 13).
    void fail_library_job(LibraryJob& job, ipc::ErrorCode code, const std::string& why);
    /// fail_library_job() with Refused, and kills the worker with SIGKILL.
    void kill_library_job(LibraryJob& job, const std::string& why);
    /// Answers every job with NotSupported, and stops its worker
    /// (requirement 10).
    void stop_library_jobs();
    /// Forgets the jobs of a client that has gone (requirement 4).
    void drop_library_jobs(std::uint64_t client);
    /// How many jobs haven't been answered: `client`'s, or everyone's.
    [[nodiscard]] std::size_t
    unanswered_library_jobs(std::optional<std::uint64_t> client = {}) const;
    /// Reports what the jobs came to, once all have been answered.
    void summarize_library_jobs();
    void drain_library_log(LibraryJob& job);
    /// True if `job` may have a line in the logs (requirement 15).
    bool may_log(LibraryJob& job);

    // ---- The UI (specs/ui-process/spec.md) ----

    [[nodiscard]] std::chrono::milliseconds ui_hang_timeout() const {
        return options_->ui_hang_timeout_ms
                   ? std::chrono::milliseconds{*options_->ui_hang_timeout_ms}
                   : kUiHangTimeout;
    }
    [[nodiscard]] std::chrono::milliseconds ui_start_timeout() const {
        return options_->ui_start_timeout_ms
                   ? std::chrono::milliseconds{*options_->ui_start_timeout_ms}
                   : kUiStartTimeout;
    }
    /// Another supervisor, `holder`, runs the session: asks it for its window
    /// (requirement 13). Returns the exit status.
    int show_other_window(pid_t holder);
    /// Starts a ks-ui, or, if one can't be started, counts that as an end, and
    /// tries again until the last (requirements 6 and 7).
    void start_ui();
    std::expected<void, std::string> spawn_ui();
    /// Creates and maps the UI's log segment, and ks-ui.log, the first time.
    std::expected<void, std::string> open_ui_log();
    /// Counts an end of the supervisor's own UI. True if it was the last:
    /// there won't be another (requirements 7 and 8).
    bool last_ui_end();
    /// Reaps the supervisor's own UI if it has ended, and starts another
    /// (requirement 7).
    void reap_ui();
    /// One pass of the watch over the supervisor's own UI: pings, and a kill
    /// if it doesn't answer or doesn't attach (requirements 9 and 10).
    void watch_ui();
    void kill_ui(std::string_view why);
    /// Handles a client's AttachUi and ShowUi (requirements 3 and 13), and
    /// what the attached UI answers. The last returns false if `client` isn't
    /// the UI, or `message` answers nothing it was sent.
    void attach_ui(Client& client, std::uint32_t id);
    void show_ui(Client& client, std::uint32_t id, std::string token);
    bool ui_answered(const Client& client, const ipc::Message& message);
    /// Passes every ShowUi not yet passed on to the attached UI.
    void pass_shows();
    /// The attached UI has gone, or there won't be one: answers each ShowUi
    /// that waits with an Error that says `why`.
    void refuse_shows(const std::string& why);
    /// Asks the UI to stop, as the session stops (requirement 14).
    void tell_ui_to_stop();
    /// If the session has stopped, waits for the supervisor's own UI to end,
    /// until the stop deadline, and then kills it.
    void stop_ui();
    void drain_ui_log();
    /// The file on each deck (requirement 4).
    [[nodiscard]] ipc::msg::DeckFiles deck_files() const;
    /// Handles a client's WatchDecks.
    void watch_decks(Client& client, std::uint32_t id);
    /// Sends the files to each client that watches and has been sent others.
    void tell_deck_files();

    // ---- Keeping the machine awake (specs/health-checks/spec.md, 10b) ----

    /// Creates the keep-awake pipe (requirement 21). Returns kExitOk, or
    /// reports and returns kExitStartFailed.
    int open_keep_awake();
    /// Once a step: decides whether to keep the machine awake (requirement
    /// 22), and starts or stops the inhibitor to match (requirements 23 and
    /// 25).
    void keep_awake();
    /// True if a deck is loaded: by the engine's deck blocks, or a load sent
    /// to it that it holds or hasn't answered.
    bool deck_loaded();
    void start_inhibitor();
    /// Sends the inhibitor's process group SIGTERM, and reaps it; SIGKILL if
    /// it hasn't ended within a second.
    void stop_inhibitor();
    /// Reaps the inhibitor if it has ended, and reports it.
    void reap_inhibitor();
    void inhibitor_failed(std::string_view why);
    void drain_inhibitor_error();
    /// The state to report: blocked while the inhibitor runs.
    [[nodiscard]] ipc::msg::KeepAwakeState awake_state() const noexcept;
    /// Sends the engine KeepAwake with the state (requirement 26).
    void tell_keep_awake();
    /// When keep_awake() next has something to do, if ever.
    [[nodiscard]] std::optional<Clock::time_point> awake_deadline() const;
    /// The bytes counted against the budget.
    [[nodiscard]] std::uint64_t in_use() const;

    const Options* options_;
    std::ostream* err_;

    std::filesystem::path dir_;
    std::unique_ptr<ipc::LockFile> lock_;
    /// The state folder; empty if there's none, or it's refused. Engines lock
    /// it too.
    std::filesystem::path state_dir_;
    /// Its lock; null if it couldn't be taken, or the folder is dir_ itself.
    std::unique_ptr<ipc::LockFile> state_lock_;
    /// The folders whose engine locks an orphan may hold, in the order to look.
    std::vector<std::filesystem::path> lock_dirs_;
    /// The state folder's lock is held, or is the runtime directory's: the
    /// journal may be written (specs/session-journal/spec.md requirement 8).
    bool state_locked_ = false;
    /// The journal: its writer, this machine's boot ID, when to record next,
    /// what was last handed over, and the last valid mixer settings.
    struct JournalState {
        std::unique_ptr<JournalWriter> writer;
        std::optional<std::string> boot;
        Clock::time_point next;
        std::optional<Journal> handed;
        /// The last write failed: it's tried again every interval.
        bool failing = false;
        /// The engine whose state is recorded.
        pid_t engine = 0;
    };
    JournalState journal_;
    /// Restoring the session: the journal, and how each deck's entry is
    /// getting on (specs/session-journal/spec.md requirements 17 to 25).
    enum class RestoreStatus : std::uint8_t {
        None,     ///< The journal has no entry for it.
        Probing,  ///< Its worker has been started.
        Restored, ///< Its track is decoding, for the first engine.
        GivenUp,  ///< It wasn't restored, and is carried.
    };
    struct RestoreDeck {
        RestoreStatus status = RestoreStatus::None;
        /// The journal's entry for it.
        JournalEntry entry;
        std::uint64_t track_id = 0;
    };
    struct Restore {
        /// The journal, but for its decks, which are in `decks`.
        Journal journal;
        std::array<RestoreDeck, kJournalDecks> decks{};
    };
    /// Only while the phase is Restoring.
    Restore restore_;
    /// Entries that weren't restored, kept in the journal until a client
    /// loads or unloads the deck (requirement 24).
    std::array<std::optional<JournalEntry>, kJournalDecks> carried_{};
    /// Each restored deck's entry, as restored: carried if the first engine
    /// fails with it (requirement 27).
    std::array<std::optional<JournalEntry>, kJournalDecks> restored_{};
    /// The engine from an earlier session that this launch stopped, and when
    /// it was sent SIGTERM, or found gone (requirement 26).
    struct StoppedOrphan {
        pid_t pid = 0;
        Clock::time_point at;
    };
    std::optional<StoppedOrphan> stopped_orphan_;
    /// For the log, once it's open: they were said before that.
    std::vector<std::string> early_warnings_;
    std::unique_ptr<ipc::SegmentFactory> factory_;
    ipc::Fd state_;
    std::unique_ptr<SignalPipe> signals_;
    /// From when the handlers are installed until the supervisor is destroyed.
    std::optional<SignalsBlocked> signals_blocked_;

    /// Read once, as the session starts: it converts every line's time.
    ipc::LogClock clock_;
    /// The session folder; empty if there are no log files.
    std::filesystem::path session_;
    /// kool_spin.log; null if there are no log files.
    std::unique_ptr<LogFile> log_;
    /// The engine's log segment, kept until the supervisor exits.
    ipc::Fd engine_log_segment_;
    /// The supervisor's mapping of the engine's log segment, kept until it
    /// exits, and the reader of its ring.
    std::unique_ptr<ipc::Region> engine_log_region_;
    std::unique_ptr<ipc::LogReader> engine_log_reader_;
    /// ks-engine.log; null if it couldn't be created.
    std::unique_ptr<LogFile> engine_log_;

    /// The engine from an earlier session that this one is to stop.
    std::optional<pid_t> previous_engine_;
    /// The folder whose lock it holds.
    std::filesystem::path previous_dir_;
    pid_t engine_pid_ = 0;
    std::unique_ptr<ipc::Connection> engine_;
    std::filesystem::path engine_path_;
    /// The recording segment, with --recording.
    ipc::Fd recording_;
    /// The engine has said Ready once: there's a session to carry on.
    bool had_ready_ = false;
    /// A replacement engine is starting, or its rings are being attached
    /// (requirement 9).
    bool restarting_ = false;
    /// A resume slot was written for the first engine; and that engine
    /// failed, and one was started clean (specs/session-journal/spec.md
    /// requirement 27).
    bool restored_session_ = false;
    bool started_clean_ = false;
    /// When the engines that ended in the crash-loop window ended.
    std::vector<Clock::time_point> exits_;
    /// How many times an engine has been restarted, and when the last one
    /// was reaped.
    std::uint64_t restarts_ = 0;
    Clock::time_point reaped_;
    std::uint32_t next_request_ = 1;

    /// Hang detection (specs/hang-detection/spec.md): the supervisor's
    /// read-only mapping of the state segment, and the watch's state.
    struct Watch {
        std::unique_ptr<ipc::Region> state_view;
        std::uint64_t last_heartbeat = 0;
        Clock::time_point heartbeat_changed;
        Clock::time_point next_poll;
        Clock::time_point next_ping;
        /// When the ping that hasn't been answered was sent.
        Clock::time_point ping_sent;
        /// Its request ID; 0 if none is waiting.
        std::uint32_t ping_id = 0;
        bool watching = false;
        /// The engine's heartbeat has been seen to be non-zero: only then can
        /// it stand still (requirement 3).
        bool beating = false;
        bool hang_killed = false;
        bool unresponsive = false;
    };
    Watch watch_;

    /// Keeping the machine awake (specs/health-checks/spec.md requirements 21
    /// to 26).
    struct Awake {
        /// The keep-awake pipe: the inhibitor's standard input reads it, and
        /// every engine holds the write end.
        ipc::Fd read;
        ipc::Fd write;
        /// The inhibitor, which leads its own process group; 0 if none runs.
        pid_t pid = 0;
        /// When it was started, and the read end of its standard error.
        Clock::time_point started;
        ipc::Fd error;
        std::string error_text;
        /// A deck is loaded, or was within kAwakeGrace.
        bool wanted = false;
        /// No deck is loaded since then: the machine may sleep from then.
        std::optional<Clock::time_point> release_at;
        /// It failed: the next try.
        std::optional<Clock::time_point> retry_at;
        /// A warning was logged, and it hasn't worked since.
        bool warned = false;
        /// The state last told to the engine, and whether to tell it again
        /// even if it hasn't changed: after a Ready.
        ipc::msg::KeepAwakeState told = ipc::msg::KeepAwakeState::NotBlocked;
        bool tell_next = false;
    };
    Awake awake_;

    std::unique_ptr<ipc::Listener> listener_;
    std::vector<Client> clients_;
    std::uint64_t next_client_ = 1;
    std::vector<PendingAttach> attaches_;
    std::vector<PendingDetach> detaches_;
    std::vector<PendingUnload> unloads_;

    /// The UI (specs/ui-process/spec.md).
    struct Ui {
        /// The supervisor's own, until it's reaped, and its log. It has no
        /// connection of its own: it's a client. The log segment is kept
        /// across restarts.
        WorkerProcess process;
        /// ks-ui.log; null if it couldn't be created.
        std::unique_ptr<LogFile> log;
        /// The attached UI, whoever started it: its Client::id, and its
        /// process ID. 0 if there's none.
        std::uint64_t client = 0;
        pid_t client_pid = 0;
        /// One has attached in this session.
        bool ever_attached = false;
        /// When the supervisor's own UIs ended, in the crash-loop window.
        std::vector<Clock::time_point> exits;
        /// Time as the watch counts it (requirement 10), and how much of it
        /// has passed since the last Ping, or since the UI started, or lost
        /// its connection.
        PassClock clock;
        Clock::duration waited{0};
        /// The unanswered Ping's request ID; 0 if there's none.
        std::uint32_t ping_id = 0;
        /// It has been sent SIGKILL.
        bool killed = false;
        /// The attached UI's connection has closed since the last pass.
        bool lost = false;
        std::vector<PendingShow> shows;
        /// When the session's stop is up, once it's stopping.
        std::optional<Clock::time_point> stop_by;
    };
    Ui ui_;

    /// Library jobs (specs/library-jobs/spec.md).
    struct Library {
        /// The most workers that run at once while no deck plays.
        std::size_t pool = 1;
        /// The jobs waiting for a worker, oldest first.
        std::deque<std::unique_ptr<LibraryJob>> queue;
        /// Those whose worker has been started, and not yet reaped.
        std::vector<std::unique_ptr<LibraryJob>> started;
        std::uint64_t next_number = 1;
        PassClock clock;
        JobLogLimit log_limit;
        /// The answers since the last summary line.
        std::uint64_t read = 0;
        std::uint64_t analyzed = 0;
        std::uint64_t refused = 0;
        std::uint64_t unavailable = 0;
    };
    Library library_;

    /// The worker program, the track memory budget in bytes, and every load
    /// not yet over.
    std::filesystem::path worker_path_;
    std::uint64_t budget_ = 0;
    std::vector<std::unique_ptr<Load>> loads_;
    /// The next track ID: from 1, never reused (requirement 11).
    std::uint64_t next_track_ = 1;
    /// Each deck's latest load: the track ID of the last LoadFile a worker
    /// was started for (requirement 13).
    std::array<std::uint64_t, ipc::kStateDecks> latest_{};
    /// What latest_ holds for a deck whose latest request was an unload:
    /// never a track ID (IDs count up from 1).
    static constexpr std::uint64_t kUnloaded = std::numeric_limits<std::uint64_t>::max();
    /// ks-worker.log; null until the first worker starts, or if it couldn't
    /// be created.
    std::unique_ptr<LogFile> worker_log_;
    bool worker_log_tried_ = false;

    Phase phase_ = Phase::Starting;
    std::optional<Clock::time_point> deadline_;
    /// Set when the supervisor must exit with this status whatever the engine
    /// does: it's stopping the engine because it couldn't start.
    std::optional<int> forced_status_;
};

int Supervisor::start() {
    dir_ = options_->runtime_dir.value_or(ipc::default_runtime_directory_path());
    if (const auto opened = ipc::open_runtime_directory(dir_); !opened) {
        error(std::format("can't use the runtime directory {}: {}", dir_.string(),
                          opened.error().message()));
        return kExitStartFailed;
    }

    std::expected<ipc::LockFile, ipc::LockFile::Failure> lock =
        ipc::LockFile::acquire(dir_, ipc::kSupervisorLockName);
    if (!lock) {
        if (const std::optional<pid_t> holder = lock.error().holder) {
            if (options_->ui) {
                return show_other_window(*holder);
            }
            error(std::format("another supervisor is running (process {})", *holder));
        } else {
            error(std::format("can't take the supervisor lock: {}", lock.error().error.message()));
        }
        return kExitStartFailed;
    }
    lock_ = std::make_unique<ipc::LockFile>(std::move(*lock));
    if (const int locked = lock_state_dir(); locked != kExitOk) {
        return locked;
    }
    // Before the logs: a launch that leaves the engine running makes no
    // session folder, which would push the crashed session's out.
    if (const int checked = check_previous_engine(); checked != kExitOk) {
        return checked;
    }
    open_logs();
    start_journal();
    if (const int prepared = prepare_loading(); prepared != kExitOk) {
        return prepared;
    }

    std::filesystem::path engine;
    if (options_->engine) {
        engine = *options_->engine;
    } else if (std::expected<std::filesystem::path, std::error_code> found =
                   default_engine_path()) {
        engine = std::move(*found);
    } else {
        error(std::format("can't find ks-engine: {}", found.error().message()));
        return kExitStartFailed;
    }
    std::expected<ipc::SegmentFactory, std::error_code> factory = ipc::SegmentFactory::open(dir_);
    if (!factory) {
        error(std::format("can't create segments: {}", factory.error().message()));
        return kExitStartFailed;
    }
    factory_ = std::make_unique<ipc::SegmentFactory>(std::move(*factory));
    std::expected<ipc::Fd, std::error_code> state =
        factory_->create(ipc::SegmentKind::EngineState, ipc::kEngineStateLayoutVersion,
                         ipc::kEngineStateSegmentSize);
    if (!state) {
        error(std::format("can't create the engine-state segment: {}", state.error().message()));
        return kExitStartFailed;
    }
    state_ = std::move(*state);
    std::expected<ipc::Fd, std::error_code> engine_log =
        factory_->create(ipc::SegmentKind::Log, ipc::kLogLayoutVersion, ipc::kLogSegmentSize);
    if (!engine_log) {
        error(
            std::format("can't create the engine's log segment: {}", engine_log.error().message()));
        return kExitStartFailed;
    }
    engine_log_segment_ = std::move(*engine_log);
    std::expected<ipc::Region, ipc::MapFailure> engine_log_region =
        ipc::Region::map(engine_log_segment_.get(), ipc::SegmentKind::Log, ipc::kLogLayoutVersion,
                         ipc::Access::ReadWrite);
    if (!engine_log_region) {
        error("can't map the engine's log segment");
        return kExitStartFailed;
    }
    engine_log_region_ = std::make_unique<ipc::Region>(std::move(*engine_log_region));
    // at() checks against the size of the supervisor's own mapping.
    auto* const engine_log_ring = engine_log_region_->at<ipc::LogSegment>(ipc::kSegmentHeaderSize);
    if (engine_log_ring == nullptr) {
        error("the engine's log segment is too small");
        return kExitStartFailed;
    }
    engine_log_reader_ = std::make_unique<ipc::LogReader>(*engine_log_ring);

    std::expected<SignalPipe, std::error_code> signals = SignalPipe::install(kHandledSignals);
    if (!signals) {
        error(std::format("can't handle signals: {}", signals.error().message()));
        return kExitStartFailed;
    }
    signals_ = std::make_unique<SignalPipe>(std::move(*signals));
    signals_blocked_.emplace();

    engine_path_ = std::move(engine);
    if (options_->recording) {
        std::expected<ipc::Fd, std::error_code> recording = factory_->create(
            ipc::SegmentKind::Recording, ipc::kRecordingLayoutVersion, ipc::kRecordingSegmentSize);
        if (!recording) {
            error(
                std::format("can't create the recording segment: {}", recording.error().message()));
            return kExitStartFailed;
        }
        recording_ = std::move(*recording);
    }
    // Last, so that a launch that can't start leaves the music playing.
    if (const int stopped = stop_previous_engine(); stopped != kExitOk) {
        return stopped;
    }
    open_engine_log();
    if (const int opened = open_keep_awake(); opened != kExitOk) {
        return opened;
    }
    return begin_restore();
}

int Supervisor::lock_state_dir() {
    const ipc::StateDirectoryChoice choice =
        ipc::choose_state_directory(options_->state_dir, options_->runtime_dir.has_value());
    lock_dirs_ = {dir_};
    if (choice.source == ipc::StateDirectorySource::None) {
        return kExitOk;
    }
    constexpr std::string_view kInstead = "only the runtime directory's locks are used";
    if (!choice.path) {
        early_warning(std::format("no state folder: no home directory; {}", kInstead));
        return kExitOk;
    }
    if (const auto opened = ipc::open_state_directory(
            *choice.path, choice.source == ipc::StateDirectorySource::Named);
        !opened) {
        early_warning(std::format("can't use the state folder {}: {}; {}", choice.path->string(),
                                  ipc::describe(opened.error()), kInstead));
        return kExitOk;
    }
    state_dir_ = *choice.path;
    std::error_code ignored;
    if (std::filesystem::equivalent(state_dir_, dir_, ignored)) {
        state_locked_ = true;
        return kExitOk; // One directory, one lock.
    }
    // Whether or not it can be locked: an orphan may have locked it before the
    // disk filled up.
    lock_dirs_ = {state_dir_, dir_};
    std::expected<ipc::LockFile, ipc::LockFile::Failure> lock =
        ipc::LockFile::acquire(state_dir_, ipc::kSupervisorLockName);
    if (lock) {
        state_lock_ = std::make_unique<ipc::LockFile>(std::move(*lock));
        state_locked_ = true;
        return kExitOk;
    }
    if (lock.error().error == std::errc::resource_unavailable_try_again) {
        error(std::format("another supervisor is running in another runtime directory{}",
                          lock.error().holder
                              ? std::format(" (process {})", lock.error().holder.value_or(0))
                              : std::string{}));
        return kExitStartFailed;
    }
    early_warning(std::format("can't lock the state folder {}: {}; {}", state_dir_.string(),
                              lock.error().error.message(), kInstead));
    early_warning(std::format("without the state folder's lock, the session won't be saved in {}",
                              (state_dir_ / kJournalName).string()));
    return kExitOk;
}

std::expected<std::optional<Supervisor::Previous>, int> Supervisor::find_previous() {
    std::optional<Previous> unknown;
    for (const std::filesystem::path& dir : lock_dirs_) {
        const std::expected<std::optional<Orphan>, std::error_code> orphan =
            find_orphan(dir, sleep_for);
        if (!orphan) {
            if (dir == dir_) {
                error(std::format("can't check the engine lock: {}", orphan.error().message()));
                return std::unexpected{kExitStartFailed};
            }
            early_warning(std::format("can't check the engine lock in the state folder {}: {}",
                                      dir.string(), orphan.error().message()));
            continue;
        }
        if (!*orphan) {
            continue;
        }
        if ((*orphan)->pid) {
            return Previous{.orphan = **orphan, .dir = dir};
        }
        unknown = Previous{.orphan = **orphan, .dir = dir};
    }
    return unknown;
}

int Supervisor::check_previous_engine() {
    const std::expected<std::optional<Previous>, int> previous = find_previous();
    if (!previous) {
        return previous.error();
    }
    if (!*previous) {
        return kExitOk;
    }
    const std::optional<pid_t> pid = (*previous)->orphan.pid;
    if (!pid) {
        error("an engine from an earlier session is still running, but its lock file doesn't give "
              "its process ID: can't stop it");
        return kExitStartFailed;
    }
    error(std::format("an engine from an earlier session is still running (process {}); kool_spin "
                      "can't control it, and stopping it fades out the music",
                      *pid));
    bool stop = options_->stop_previous;
    if (!stop && can_ask(STDIN_FILENO, STDERR_FILENO)) {
        // No signal handlers are installed yet: Ctrl-C ends kool_spin, and
        // the engine plays on (requirement 10).
        *err_ << "Stop it and start a new session? [y/N] " << std::flush;
        stop = read_answer(STDIN_FILENO);
    }
    if (!stop) {
        error("left it running; kool_spin --stop-previous stops it and starts a new session");
        return kExitStartFailed;
    }
    previous_engine_ = pid;
    previous_dir_ = (*previous)->dir;
    return kExitOk;
}

int Supervisor::stop_previous_engine() {
    if (!previous_engine_) {
        return kExitOk;
    }
    // spawn_engine() would find this out too late.
    if (!is_executable_file(engine_path_)) {
        error(std::format("can't use {} as ks-engine: it isn't an executable file; left the engine "
                          "from an earlier session running",
                          engine_path_.string()));
        return kExitStartFailed;
    }
    // stop_orphan() sends SIGTERM, if the orphan is still there, as soon as
    // it has checked the lock.
    stopped_orphan_ = StoppedOrphan{.pid = *previous_engine_, .at = Clock::now()};
    const std::expected<Stopped, std::string> stopped =
        stop_orphan(previous_dir_, *previous_engine_, sleep_for);
    if (!stopped) {
        error(std::format("can't stop the engine from an earlier session: {}", stopped.error()));
        return kExitStartFailed;
    }
    switch (*stopped) {
    case Stopped::Gone:
        report(ipc::LogLevel::Info,
               std::format("the engine from an earlier session (process {}) has already ended",
                           *previous_engine_),
               true);
        break;
    case Stopped::Faded:
        report(ipc::LogLevel::Info,
               std::format("stopped the engine from an earlier session (process {})",
                           *previous_engine_),
               true);
        break;
    case Stopped::Killed:
        warning(std::format("the engine from an earlier session (process {}) didn't stop in {} s, "
                            "and was killed",
                            *previous_engine_, kEngineStopTimeout.count()));
        break;
    }
    // It may have held a lock in each folder, and they don't come free at the
    // same moment: the engine just stopped isn't another one.
    const Clock::time_point deadline = Clock::now() + kOrphanKillTimeout;
    std::expected<std::optional<Previous>, int> another = find_previous();
    while (another && *another && (*another)->orphan.pid == previous_engine_ &&
           Clock::now() < deadline) {
        sleep_for(kOrphanPoll);
        another = find_previous();
    }
    if (!another) {
        return another.error();
    }
    if (!*another) {
        return kExitOk;
    }
    const std::optional<pid_t> pid = (*another)->orphan.pid;
    error(std::format("another engine from an earlier session is still running{}",
                      pid ? std::format(" (process {})", *pid) : std::string{}));
    return kExitStartFailed;
}

std::expected<void, std::string> Supervisor::spawn_engine(bool clean) {
    std::expected<std::pair<ipc::Fd, ipc::Fd>, std::error_code> pair = ipc::socket_pair();
    if (!pair || !set_nonblocking_cloexec(pair->first.get())) {
        return std::unexpected{std::string{"can't create the engine's socket"}};
    }
    std::vector<std::string> args{"--supervisor-fd", "3", "--state-fd",    "4",
                                  "--log-fd",        "5", "--runtime-dir", dir_.string()};
    std::vector<Inherit> fds{Inherit{.parent = pair->second.get(), .child = 3},
                             Inherit{.parent = state_.get(), .child = 4},
                             Inherit{.parent = engine_log_segment_.get(), .child = 5}};
    if (!state_dir_.empty()) {
        args.insert(args.end(), {"--state-dir", state_dir_.string()});
    }
    if (recording_.valid()) {
        args.insert(args.end(), {"--record-fd", "6"});
        fds.push_back(Inherit{.parent = recording_.get(), .child = 6});
    }
    // Tracks, then the keep-awake pipe, from descriptor 7.
    int next = 7;
    if (clean) {
        args.emplace_back("--clean");
    } else {
        // The tracks the engine holds, in the order of their IDs, from
        // descriptor 7 (requirement 4).
        std::vector<const Load*> held;
        for (const std::unique_ptr<Load>& load : loads_) {
            if (load->segment.valid() &&
                (load->engine == EngineHold::Holds || load->engine == EngineHold::Waiting)) {
                held.push_back(load.get());
            }
        }
        std::ranges::sort(held, {}, &Load::track_id);
        if (held.size() > kRestartTracks) {
            held.resize(kRestartTracks);
        }
        for (const Load* const load : held) {
            args.insert(args.end(), {"--track", std::format("{}:{}", load->track_id, next)});
            fds.push_back(Inherit{.parent = load->segment.get(), .child = next});
            ++next;
        }
    }
    if (awake_.write.valid()) {
        args.insert(args.end(), {"--keep-awake-fd", std::to_string(next)});
        fds.push_back(Inherit{.parent = awake_.write.get(), .child = next});
    }
    args.insert(args.end(), options_->engine_args.begin(), options_->engine_args.end());
    const std::expected<pid_t, std::error_code> pid = spawn(engine_path_, args, fds);
    if (!pid) {
        return std::unexpected{
            std::format("can't start {}: {}", engine_path_.string(), pid.error().message())};
    }
    stop_watch();
    engine_pid_ = *pid;
    journal_.engine = *pid;
    engine_ = std::make_unique<ipc::Connection>(std::move(pair->first));
    info(std::format("started ks-engine (process {})", engine_pid_));
    deadline_ = Clock::now() + ready_timeout();
    return {};
}

std::optional<int> Supervisor::engine_gone() {
    engine_pid_ = 0;
    engine_.reset();
    reaped_ = Clock::now();
    answer_waiting_requests();
    const std::chrono::milliseconds window = crash_window();
    for (;;) {
        const Clock::time_point now = Clock::now();
        exits_.push_back(now);
        std::erase_if(exits_, [&](Clock::time_point at) { return now - at > window; });
        if (exits_.size() > kCleanRestartExit) {
            error("ks-engine keeps failing; not restarting it");
            listener_.reset();
            clients_.clear();
            return kExitEngineFailed;
        }
        const bool clean = exits_.size() == kCleanRestartExit;
        ++restarts_;
        info(std::format("restarting ks-engine (restart {})", restarts_));
        if (clean) {
            info("starting it clean: its decks come back empty and paused");
            wipe_state();
            // The new engine holds no track.
            for (const std::unique_ptr<Load>& load : loads_) {
                if (load->engine == EngineHold::Holds) {
                    load->engine = EngineHold::Done;
                    signal_worker(*load, SIGTERM);
                }
            }
        }
        restarting_ = true;
        phase_ = Phase::Starting;
        const std::expected<void, std::string> started = spawn_engine(clean);
        if (started) {
            return std::nullopt;
        }
        error(started.error());
    }
}

void Supervisor::answer_waiting_requests() {
    const std::string why = "ks-engine restarted; ask again";
    for (const std::unique_ptr<Load>& load : loads_) {
        if (load->engine == EngineHold::Waiting) {
            load->engine = EngineHold::Done;
            refuse_load(*load, ipc::ErrorCode::Unavailable, why);
            signal_worker(*load, SIGTERM);
        }
    }
    for (const PendingAttach& pending : std::exchange(attaches_, {})) {
        if (pending.reattach) {
            continue;
        }
        if (Client* const client = find_client(pending.client)) {
            client->opening = false;
            warning(std::format("refused client '{}' a ring: {}", client->name, why));
            send_to_client(*client,
                           error_message(pending.client_request, ipc::ErrorCode::Unavailable, why));
        }
    }
    for (const PendingUnload& pending : std::exchange(unloads_, {})) {
        if (Client* const client = find_client(pending.client)) {
            send_to_client(*client,
                           error_message(pending.client_request, ipc::ErrorCode::Unavailable, why));
        }
    }
    // The rings of the Detaches that waited are gone with the engine.
    detaches_.clear();
}

void Supervisor::wipe_state() {
    std::expected<ipc::Region, ipc::MapFailure> region =
        ipc::Region::map(state_.get(), ipc::SegmentKind::EngineState,
                         ipc::kEngineStateLayoutVersion, ipc::Access::ReadWrite);
    if (!region) {
        warning("can't map the engine-state segment to clear it");
        return;
    }
    const std::span<std::byte> bytes = region->bytes();
    if (bytes.size() > ipc::kSegmentHeaderSize) {
        std::ranges::fill(bytes.subspan(ipc::kSegmentHeaderSize), std::byte{0});
    }
}

void Supervisor::reattach_rings() {
    for (Client& client : clients_) {
        if (client.dropped || !client.ring) {
            continue;
        }
        const std::uint32_t request = next_request();
        attaches_.push_back(PendingAttach{.request = request,
                                          .client = client.id,
                                          .client_request = 0,
                                          .slot = client.ring->slot,
                                          .reattach = true,
                                          .segment = {}});
        const std::array<int, 1> fds{client.ring->segment.get()};
        send_to_engine(ipc::Message{.request_id = request,
                                    .body = ipc::msg::Attach{.slot = client.ring->slot}},
                       fds);
    }
    settle_restart();
}

void Supervisor::settle_restart() {
    if (restarting_ && phase_ == Phase::Running &&
        std::ranges::none_of(attaches_, &PendingAttach::reattach)) {
        restarting_ = false;
    }
}

std::optional<std::uint32_t> Supervisor::free_slot() const {
    std::array<bool, ipc::kStateClients> used{};
    const auto take = [&used](std::uint32_t slot) {
        if (slot < used.size()) {
            std::span{used}[slot] = true;
        }
    };
    for (const Client& client : clients_) {
        if (client.ring) {
            take(client.ring->slot);
        }
    }
    for (const PendingAttach& pending : attaches_) {
        take(pending.slot);
    }
    // A slot whose Detach is still waiting is free to ask for: the engine
    // refuses the Attach until it has let the old ring go, and the client
    // asks again.
    for (std::uint32_t slot = 0; slot < used.size(); ++slot) {
        if (!std::span{used}[slot]) {
            return slot;
        }
    }
    return std::nullopt;
}

void Supervisor::open_recording(Client& client, std::uint32_t id) {
    if (!recording_.valid()) {
        send_to_client(client, error_message(id, ipc::ErrorCode::NotSupported,
                                             "kool_spin wasn't started with --recording"));
        return;
    }
    const std::array<int, 1> fds{recording_.get()};
    send_to_client(client, ipc::Message{.request_id = id, .body = ipc::msg::RecordingOpened{}},
                   fds);
}

bool Supervisor::refuse_while_restarting(Client& client, std::uint32_t id) {
    if (stopping()) {
        return false;
    }
    if (!restarting_) {
        if (!watch_.unresponsive) {
            return false;
        }
        // The engine is running but its control thread isn't answering
        // (specs/hang-detection/spec.md requirement 13).
        send_to_client(
            client, error_message(id, ipc::ErrorCode::Unavailable, "ks-engine is not answering"));
        return true;
    }
    send_to_client(client,
                   error_message(id, ipc::ErrorCode::Unavailable, "ks-engine is restarting"));
    return true;
}

// ---- Hang detection (specs/hang-detection/spec.md) ----------------------------

void Supervisor::start_watch() {
    const Clock::time_point now = Clock::now();
    watch_.watching = true;
    watch_.hang_killed = false;
    watch_.unresponsive = false;
    watch_.ping_id = 0;
    watch_.heartbeat_changed = now;
    watch_.next_poll = now + heartbeat_poll();
    // The first ping is one interval after Ready (requirement 12).
    watch_.next_ping = now + ping_interval();
    watch_.beating = false;
    watch_.last_heartbeat = 0;
}

void Supervisor::stop_watch() noexcept {
    watch_.watching = false;
    watch_.beating = false;
    watch_.hang_killed = false;
    watch_.unresponsive = false;
    watch_.ping_id = 0;
}

std::optional<ipc::EngineStatus> Supervisor::read_status() {
    if (!watch_.state_view) {
        std::expected<ipc::Region, ipc::MapFailure> region =
            ipc::Region::map(state_.get(), ipc::SegmentKind::EngineState,
                             ipc::kEngineStateLayoutVersion, ipc::Access::ReadOnly);
        if (!region) {
            return std::nullopt;
        }
        watch_.state_view = std::make_unique<ipc::Region>(std::move(*region));
    }
    // at() checks against the size of the supervisor's own mapping.
    auto* const state = watch_.state_view->at<ipc::EngineState>(ipc::kSegmentHeaderSize);
    if (state == nullptr) {
        return std::nullopt;
    }
    return ipc::SeqlockReader<ipc::EngineStatus>{state->status}.try_read(1'000);
}

bool Supervisor::any_deck_playing() const {
    auto* const state = watch_.state_view
                            ? watch_.state_view->at<ipc::EngineState>(ipc::kSegmentHeaderSize)
                            : nullptr;
    if (state == nullptr) {
        return true;
    }
    for (auto& slot : state->decks) {
        const std::optional<ipc::DeckState> deck =
            ipc::SeqlockReader<ipc::DeckState>{slot}.try_read(1'000);
        // A deck that can't be read counts as playing (requirement 11). One
        // that has published nothing isn't.
        if (!deck || (deck->heartbeat != 0 && (deck->flags & ipc::kDeckPlaying) != 0)) {
            return true;
        }
    }
    return false;
}

void Supervisor::pong(std::uint32_t id) {
    if (id == 0 || id != watch_.ping_id) {
        return;
    }
    watch_.ping_id = 0;
    if (watch_.unresponsive) {
        watch_.unresponsive = false;
        info("ks-engine control thread answering again");
    }
}

void Supervisor::kill_hung_engine(std::string_view why) {
    watch_.hang_killed = true;
    warning(std::format("ks-engine {}; killing it", why));
    if (engine_pid_ > 0) {
        ::kill(engine_pid_, SIGKILL);
    }
}

void Supervisor::watch_engine() {
    if (!watch_.watching || watch_.hang_killed || phase_ != Phase::Running || engine_pid_ <= 0 ||
        !engine_ || stopping()) {
        return;
    }
    const Clock::time_point now = Clock::now();
    const auto ms = [](Clock::duration d) {
        return std::chrono::duration_cast<std::chrono::milliseconds>(d).count();
    };

    // Pings: one at a time, one interval apart.
    if (watch_.ping_id == 0 && now >= watch_.next_ping) {
        watch_.ping_id = next_request();
        watch_.ping_sent = now;
        watch_.next_ping = now + ping_interval();
        send_to_engine(ipc::Message{.request_id = watch_.ping_id, .body = ipc::msg::Ping{}});
    }
    if (watch_.ping_id != 0 && !watch_.unresponsive &&
        now - watch_.ping_sent >= ping_interval() * kEnginePingLimitIntervals) {
        watch_.unresponsive = true;
        warning("ks-engine control thread not answering");
    }

    if (now < watch_.next_poll) {
        return;
    }
    watch_.next_poll = now + heartbeat_poll();

    // The heartbeat: a read that fails is tried again at the next poll.
    if (const std::optional<ipc::EngineStatus> status = read_status()) {
        if (status->heartbeat != 0 && !watch_.beating) {
            watch_.beating = true;
            watch_.last_heartbeat = status->heartbeat;
            watch_.heartbeat_changed = now;
        } else if (status->heartbeat != watch_.last_heartbeat) {
            watch_.last_heartbeat = status->heartbeat;
            watch_.heartbeat_changed = now;
        }
    }
    // A heartbeat that has never been non-zero gets kHeartbeatStartGrace
    // (requirement 3), or the hang timeout if that is longer.
    const std::chrono::milliseconds limit =
        watch_.beating ? hang_timeout() : std::max(hang_timeout(), kHeartbeatStartGrace);
    if (now - watch_.heartbeat_changed >= limit) {
        const auto waited = ms(now - watch_.heartbeat_changed);
        kill_hung_engine(watch_.beating ? std::format("heartbeat stopped for {} ms", waited)
                                        : std::format("heartbeat never started in {} ms", waited));
        return;
    }
    // An engine whose control thread doesn't answer is killed only once no
    // deck plays: that would interrupt audio that still works.
    if (watch_.unresponsive && !any_deck_playing()) {
        kill_hung_engine(std::format("control thread not answering for {} ms and no deck is "
                                     "playing",
                                     ms(now - watch_.ping_sent)));
    }
}

void Supervisor::open_logs() {
    clock_ = ipc::LogClock::now();
    constexpr std::string_view kInstead = "log lines go to standard error";
    const std::optional<std::filesystem::path> dir =
        options_->log_dir ? options_->log_dir : default_log_dir();
    if (!dir) {
        warning(std::format("no log folder: HOME isn't set to an absolute path; {}", kInstead));
        return;
    }
    if (const std::error_code failed = create_log_dir(*dir)) {
        warning(std::format("can't create the log folder {}: {}; {}", dir->string(),
                            failed.message(), kInstead));
        return;
    }
    remove_old_sessions(*dir);
    const std::optional<std::string> name = session_name(clock_, ::getpid());
    if (!name) {
        warning(std::format("can't name a session folder in {}: the clock is out of range; {}",
                            dir->string(), kInstead));
        return;
    }
    const std::filesystem::path session = *dir / *name;
    if (::mkdir(session.c_str(), 0700) != 0) {
        warning(std::format("can't create the session folder {}: {}; {}", session.string(),
                            std::error_code{errno, std::system_category()}.message(), kInstead));
        return;
    }
    const std::filesystem::path file = session / "kool_spin.log";
    std::expected<LogFile, std::error_code> log = LogFile::create(file, "kool_spin", clock_);
    if (!log) {
        warning(
            std::format("can't create {}: {}; {}", file.string(), log.error().message(), kInstead));
        return;
    }
    session_ = session;
    log_ = std::make_unique<LogFile>(std::move(*log));
    for (const std::string& line : early_warnings_) {
        static_cast<void>(log_->write(steady_now_ns(), ipc::LogLevel::Warning, line));
    }
    early_warnings_.clear();
}

void Supervisor::open_engine_log() {
    if (session_.empty()) {
        return;
    }
    const std::filesystem::path file = session_ / "ks-engine.log";
    std::expected<LogFile, std::error_code> log = LogFile::create(file, "ks-engine", clock_);
    if (!log) {
        warning(std::format("can't create {}: {}; the engine's lines go to standard error",
                            file.string(), log.error().message()));
        return;
    }
    engine_log_ = std::make_unique<LogFile>(std::move(*log));
}

void Supervisor::drain_engine_log() {
    if (!engine_log_reader_ || engine_log_reader_->corrupt()) {
        return;
    }
    for (std::size_t i = 0; i < ipc::kLogRingCapacity; ++i) {
        const std::optional<ipc::LogRecord> record = engine_log_reader_->next();
        if (!record) {
            break;
        }
        engine_line(*record);
    }
    const std::uint64_t dropped =
        engine_log_reader_->corrupt() ? 0 : engine_log_reader_->take_dropped();
    if (engine_log_reader_->corrupt()) {
        constexpr std::string_view kCorrupt =
            "the engine's log ring is corrupt; it won't be read again";
        engine_note(ipc::LogLevel::Error, kCorrupt);
        error(kCorrupt);
        return;
    }
    if (dropped > 0) {
        engine_note(ipc::LogLevel::Warning,
                    std::format("{} {} dropped because the engine's log ring was full", dropped,
                                dropped == 1 ? "line was" : "lines were"));
    }
}

void Supervisor::engine_line(const ipc::LogRecord& record) {
    if (engine_file()) {
        static_cast<void>(engine_log_->write(record));
        if (engine_file_ok()) {
            return;
        }
    }
    *err_ << "ks-engine: " << ipc::format_log_record(clock_, record) << '\n' << std::flush;
}

void Supervisor::engine_note(ipc::LogLevel level, std::string_view text) {
    const std::uint64_t now = steady_now_ns();
    if (engine_file()) {
        static_cast<void>(engine_log_->write(now, level, text));
        if (engine_file_ok()) {
            return;
        }
    }
    *err_ << "ks-engine: " << ipc::format_log_line(clock_, now, level, text) << '\n' << std::flush;
}

bool Supervisor::engine_file_ok() {
    const std::optional<std::error_code> failed = engine_log_->error();
    if (!failed) {
        return true;
    }
    error(std::format("ks-engine.log failed: {}; the engine's lines go to standard error",
                      failed->message()));
    return false;
}

int Supervisor::poll_wait() const {
    // While the engine runs, its log ring is read at least every
    // kLogDrainInterval (specs/logs/spec.md requirement 14).
    int timeout = poll_timeout(deadline_);
    if (const std::optional<Clock::time_point> awake = awake_deadline()) {
        const int left = poll_timeout(awake);
        timeout = timeout == -1 ? left : std::min(timeout, left);
    }
    if (engine_pid_ > 0) {
        const auto drain = static_cast<int>(kLogDrainInterval.count());
        timeout = timeout == -1 ? drain : std::min(timeout, drain);
        // And the watch's poll (specs/hang-detection/spec.md requirement 2).
        if (watch_.watching) {
            const auto watch = static_cast<int>(heartbeat_poll().count());
            timeout = std::min(timeout, watch);
        }
        // And the journal's (specs/session-journal/spec.md requirement 9).
        if (journal_.writer && phase_ == Phase::Running) {
            const int journal = poll_timeout(journal_.next);
            timeout = timeout == -1 ? journal : std::min(timeout, journal);
        }
    }
    return timeout;
}

std::optional<int> Supervisor::step() {
    // The signal pipe, the engine, the listener, then each client.
    std::vector<pollfd> polled;
    polled.push_back({.fd = signals_->read_end(), .events = POLLIN, .revents = 0});
    const auto out_if = [](const ipc::Connection& c) -> short {
        return c.has_queued() ? static_cast<short>(POLLIN | POLLOUT) : static_cast<short>(POLLIN);
    };
    polled.push_back({.fd = engine_ ? engine_->socket() : -1,
                      .events = engine_ ? out_if(*engine_) : static_cast<short>(0),
                      .revents = 0});
    polled.push_back({.fd = listener_ ? listener_->socket() : -1, .events = POLLIN, .revents = 0});
    const std::size_t polled_clients = clients_.size();
    for (const Client& client : clients_) {
        polled.push_back(
            {.fd = client.connection.socket(), .events = out_if(client.connection), .revents = 0});
    }
    // Then each worker with an open connection. Loads are only erased at the
    // end of a step, so these pointers stay valid through it.
    std::vector<Load*> polled_loads;
    for (const std::unique_ptr<Load>& load : loads_) {
        if (load->worker) {
            polled.push_back(
                {.fd = load->worker->socket(), .events = out_if(*load->worker), .revents = 0});
            polled_loads.push_back(load.get());
        }
    }
    // Then each library worker, whose jobs are only erased at the end too.
    const std::size_t first_job = polled.size();
    const std::vector<LibraryJob*> polled_jobs = poll_library_workers(polled);
    const int timeout = poll_wait();
    const int ready = [&] {
        const SignalsLetIn let_in;
        return ::poll(polled.data(), static_cast<nfds_t>(polled.size()), timeout);
    }();
    if (ready == -1 && errno != EINTR) {
        error(std::format("poll failed: {}",
                          std::error_code{errno, std::system_category()}.message()));
    }
    drain_engine_log();
    drain_worker_logs();
    drain_ui_log();

    if (const std::optional<int> status = handle_signals()) {
        return status;
    }
    if (polled[1].revents != 0 && engine_) {
        handle_engine(polled[1].revents);
    }
    if (polled[2].revents != 0 && listener_) {
        accept_clients();
    }
    // Clients accepted just now weren't polled: they come after the others.
    for (std::size_t i = 0; i < polled_clients; ++i) {
        if (const short events = polled[3 + i].revents; events != 0) {
            handle_client(clients_[i], events);
        }
    }
    for (std::size_t i = 0; i < polled_loads.size(); ++i) {
        if (const short events = polled[3 + polled_clients + i].revents; events != 0) {
            handle_worker(*polled_loads[i], events);
        }
    }
    handle_library_workers(polled_jobs, std::span{polled}.subspan(first_job));
    std::erase_if(clients_, [](const Client& client) { return client.dropped; });
    std::erase_if(ui_.shows,
                  [this](const PendingShow& show) { return find_client(show.client) == nullptr; });
    tell_deck_files();
    // Closes each finished load's segment, and frees what it counted.
    std::erase_if(loads_, [](const std::unique_ptr<Load>& load) { return load->over(); });
    watch_engine();
    watch_ui();
    keep_awake();
    record_journal();
    check_journal();
    if (const std::optional<int> status = settle_restore()) {
        return status;
    }
    run_library_jobs();
    return deadline_passed();
}

std::optional<int> Supervisor::handle_signals() {
    for (const int signal : signals_->take()) {
        if (signal != SIGCHLD) {
            if (phase_ == Phase::Restoring) {
                // No engine yet: the workers stop as the supervisor exits, and
                // the journal is left as it was (specs/session-journal/spec.md
                // requirement 28).
                info(std::format("stopping: got signal {} while restoring the session", signal));
                return kExitOk;
            }
            begin_stop(std::format("got signal {}", signal));
            continue;
        }
        reap_workers();
        reap_inhibitor();
        reap_ui();
        if (engine_pid_ <= 0) {
            continue;
        }
        int status = 0;
        pid_t reaped = ::waitpid(engine_pid_, &status, WNOHANG);
        while (reaped == -1 && errno == EINTR) {
            reaped = ::waitpid(engine_pid_, &status, WNOHANG);
        }
        if (reaped == engine_pid_) {
            return engine_exited(status);
        }
    }
    return std::nullopt;
}

std::optional<int> Supervisor::engine_exited(int status) {
    take_last_ready();
    engine_pid_ = 0;
    stop_watch();
    // Its last lines, before how it ended (requirement 14).
    drain_engine_log();
    const std::string how = how_it_ended(status);
    const bool clean = WIFEXITED(status) && WEXITSTATUS(status) == 0;
    if (forced_status_) {
        // The supervisor is stopping it after a failure it has reported.
        report(clean ? ipc::LogLevel::Info : ipc::LogLevel::Error,
               std::format("ks-engine {}", how));
        return forced_status_;
    }
    switch (phase_) {
    case Phase::Restoring: // No engine runs yet.
    case Phase::Starting:
        if (!had_ready_) {
            if (may_start_clean()) {
                return start_clean(how);
            }
            error(std::format("ks-engine {} before it was ready", how));
            return kExitStartFailed;
        }
        error(std::format("ks-engine {}", how));
        return engine_gone();
    case Phase::Running:
        error(std::format("ks-engine {}", how));
        return engine_gone();
    case Phase::Terminating:
        error(std::format("ks-engine {}", how));
        return kExitEngineFailed;
    case Phase::Stopping:
        break;
    }
    if (!clean) {
        error(std::format("ks-engine {} while stopping", how));
        return kExitEngineFailed;
    }
    info("ks-engine stopped");
    // Done only once every worker has ended too, by the stop deadline.
    stop_workers(deadline_.value_or(Clock::now()));
    stop_ui();
    for (Client& client : clients_) {
        for (const std::uint32_t id : std::exchange(client.stops, {})) {
            send_to_client(client, ipc::Message{.request_id = id, .body = ipc::msg::Done{}});
        }
    }
    flush_clients();
    return kExitOk;
}

void Supervisor::take_last_ready() {
    if (phase_ != Phase::Starting || !engine_) {
        return;
    }
    // Its exit can reach the supervisor before what it sent just before: an
    // engine that said Ready and died at once was ready. The connection goes
    // first, so that nothing the Ready sets off is sent to a dead engine.
    const std::unique_ptr<ipc::Connection> last = std::move(engine_);
    for (;;) {
        const std::expected<std::optional<ipc::ReceivedFrame>, ipc::ConnectionFailure> received =
            last->receive();
        if (!received || !*received) {
            return;
        }
        const std::expected<ipc::Message, ipc::MessageError> message =
            ipc::decode((*received)->frame);
        if (message && std::holds_alternative<ipc::msg::Ready>(message->body)) {
            handle_engine_message(*message);
            return;
        }
    }
}

void Supervisor::handle_engine(short events) {
    if ((events & POLLOUT) != 0 && !engine_->flush()) {
        engine_failed("couldn't be written to");
        return;
    }
    for (;;) {
        std::expected<std::optional<ipc::ReceivedFrame>, ipc::ConnectionFailure> received =
            engine_->receive();
        if (!received) {
            if (received.error().error == ipc::ConnectionError::BadFrame) {
                send_to_engine(error_message(0, ipc::ErrorCode::BadMessage, "a bad frame"));
                engine_failed("sent a bad frame");
            } else {
                engine_failed("closed");
            }
            return;
        }
        const std::optional<ipc::ReceivedFrame>& frame = *received;
        if (!frame) {
            return;
        }
        const std::expected<ipc::Message, ipc::MessageError> message = ipc::decode(frame->frame);
        if (!message) {
            send_to_engine(error_message(frame->frame.request_id, ipc::ErrorCode::BadMessage,
                                         "a message that doesn't decode"));
            engine_failed("sent a message that doesn't decode");
            return;
        }
        handle_engine_message(*message);
        if (!engine_) {
            return;
        }
    }
}

void Supervisor::handle_engine_message(const ipc::Message& message) {
    const std::uint32_t id = message.request_id;
    if (std::holds_alternative<ipc::msg::Ready>(message.body) && phase_ == Phase::Starting &&
        had_ready_) {
        info("ks-engine is ready");
        phase_ = Phase::Running;
        deadline_.reset();
        start_watch();
        info(std::format(
            "ks-engine restarted in {} ms",
            std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - reaped_).count()));
        awake_.tell_next = true;
        tell_keep_awake();
        reattach_rings();
        return;
    }
    if (std::holds_alternative<ipc::msg::Ready>(message.body) && phase_ == Phase::Starting) {
        info("ks-engine is ready");
        std::expected<ipc::Listener, std::error_code> listener = ipc::Listener::open(dir_);
        if (!listener) {
            error(std::format("can't open the supervisor socket: {}", listener.error().message()));
            forced_status_ = kExitStartFailed;
            begin_stop("it couldn't start");
            return;
        }
        listener_ = std::make_unique<ipc::Listener>(std::move(*listener));
        had_ready_ = true;
        phase_ = Phase::Running;
        deadline_.reset();
        start_watch();
        awake_.tell_next = true;
        tell_keep_awake();
        if (options_->ui) {
            start_ui();
        }
        return;
    }
    if (std::holds_alternative<ipc::msg::Pong>(message.body)) {
        pong(id);
    } else if (std::holds_alternative<ipc::msg::Ping>(message.body)) {
        send_to_engine(ipc::Message{.request_id = id, .body = ipc::msg::Pong{}});
    } else if (const auto* const error = std::get_if<ipc::msg::Error>(&message.body)) {
        if (!attach_refused(id, *error) && !detach_refused(id, *error) &&
            !load_track_refused(id, *error) && !unload_refused(id, *error)) {
            warning(std::format("ks-engine reported an error: {}", error->text));
        }
    } else if (handle_engine_track_message(message)) {
        // Done.
    } else if (const auto* const attached = std::get_if<ipc::msg::Attached>(&message.body)) {
        if (!ring_attached(id, attached->slot)) {
            send_to_engine(error_message(id, ipc::ErrorCode::NotSupported, "answers no Attach"));
        }
    } else if (std::holds_alternative<ipc::msg::Detached>(message.body)) {
        if (!ring_detached(id)) {
            send_to_engine(error_message(id, ipc::ErrorCode::NotSupported, "answers no Detach"));
        }
    } else if (!std::holds_alternative<ipc::msg::Done>(message.body)) {
        send_to_engine(error_message(id, ipc::ErrorCode::NotSupported, "not from the engine"));
    }
}

bool Supervisor::handle_engine_track_message(const ipc::Message& message) {
    const std::uint32_t id = message.request_id;
    if (std::holds_alternative<ipc::msg::TrackLoaded>(message.body)) {
        if (!track_loaded(id)) {
            send_to_engine(error_message(id, ipc::ErrorCode::NotSupported, "answers no LoadTrack"));
        }
    } else if (std::holds_alternative<ipc::msg::DeckUnloaded>(message.body)) {
        if (!deck_unloaded(id)) {
            send_to_engine(
                error_message(id, ipc::ErrorCode::NotSupported, "answers no UnloadDeck"));
        }
    } else if (const auto* const released = std::get_if<ipc::msg::TrackReleased>(&message.body)) {
        if (!track_released(released->track_id)) {
            warning(std::format("ks-engine released track {}, which it doesn't hold",
                                released->track_id));
            send_to_engine(
                error_message(id, ipc::ErrorCode::NotSupported, "no such track is held"));
        }
    } else {
        return false;
    }
    return true;
}

void Supervisor::send_to_engine(const ipc::Message& message, std::span<const int> fds) {
    if (!engine_) {
        return;
    }
    const std::expected<ipc::Frame, ipc::MessageError> frame = ipc::encode(message);
    if (!frame || !engine_->send(*frame, fds) || !engine_->flush()) {
        engine_failed("couldn't be written to");
    }
}

std::uint32_t Supervisor::next_request() {
    if (next_request_ == 0) {
        next_request_ = 1;
    }
    return next_request_++;
}

Client* Supervisor::find_client(std::uint64_t id) {
    for (Client& client : clients_) {
        if (client.id == id) {
            return client.dropped ? nullptr : &client;
        }
    }
    return nullptr;
}

void Supervisor::open_ring(Client& client, std::uint32_t id) {
    info(std::format("client '{}' asked for a ring", client.name));
    if (client.ring || client.opening) {
        warning(std::format("refused client '{}' a second ring", client.name));
        send_to_client(client, error_message(id, ipc::ErrorCode::NotSupported,
                                             "a client has one ring at a time"));
        return;
    }
    if (refuse_while_restarting(client, id)) {
        return;
    }
    if (phase_ != Phase::Running) {
        warning(std::format("refused client '{}' a ring: stopping", client.name));
        send_to_client(client, error_message(id, ipc::ErrorCode::NotSupported, "stopping"));
        return;
    }
    std::expected<ipc::Fd, std::error_code> segment =
        factory_->create(ipc::SegmentKind::CommandRing, ipc::kCommandRingLayoutVersion,
                         ipc::kCommandRingSegmentSize);
    if (!segment) {
        const std::string why =
            std::format("can't create a ring segment: {}", segment.error().message());
        warning(std::format("refused client '{}' a ring: {}", client.name, why));
        send_to_client(client, error_message(id, ipc::ErrorCode::Unavailable, why));
        return;
    }
    const std::optional<std::uint32_t> slot = free_slot();
    if (!slot) {
        warning(std::format("refused client '{}' a ring: no client slot is free", client.name));
        send_to_client(client,
                       error_message(id, ipc::ErrorCode::Unavailable, "no client slot is free"));
        return;
    }
    const std::uint32_t request = next_request();
    const std::array<int, 1> fds{segment->get()};
    client.opening = true;
    attaches_.push_back(PendingAttach{.request = request,
                                      .client = client.id,
                                      .client_request = id,
                                      .slot = *slot,
                                      .reattach = false,
                                      .segment = std::move(*segment)});
    send_to_engine(ipc::Message{.request_id = request, .body = ipc::msg::Attach{.slot = *slot}},
                   fds);
}

bool Supervisor::ring_attached(std::uint32_t id, std::uint32_t slot) {
    const auto found = std::ranges::find(attaches_, id, &PendingAttach::request);
    if (found == attaches_.end()) {
        return false;
    }
    PendingAttach pending = std::move(*found);
    attaches_.erase(found);
    if (pending.reattach) {
        info(std::format("the ring in slot {} was attached again", slot));
        settle_restart();
        return true;
    }
    Client* const client = find_client(pending.client);
    if (client == nullptr) {
        // Its client left while the ring was being opened.
        detach_ring(slot, std::move(pending.segment));
        return true;
    }
    client->opening = false;
    info(std::format("client '{}' opened a ring in slot {}", client->name, slot));
    const std::array<int, 1> fds{pending.segment.get()};
    // The ring is the client's before the answer is sent: if sending drops
    // the client, drop() detaches it.
    client->ring =
        std::make_unique<Ring>(Ring{.slot = slot, .segment = std::move(pending.segment)});
    send_to_client(*client,
                   ipc::Message{.request_id = pending.client_request,
                                .body = ipc::msg::RingOpened{.slot = slot}},
                   fds);
    return true;
}

bool Supervisor::ring_detached(std::uint32_t id) {
    const auto found = std::ranges::find(detaches_, id, &PendingDetach::request);
    if (found == detaches_.end()) {
        return false;
    }
    info(std::format("the ring in slot {} was detached", found->slot));
    detaches_.erase(found);
    return true;
}

bool Supervisor::attach_refused(std::uint32_t id, const ipc::msg::Error& error) {
    const auto found = std::ranges::find(attaches_, id, &PendingAttach::request);
    if (found == attaches_.end()) {
        return false;
    }
    const PendingAttach pending = std::move(*found);
    attaches_.erase(found);
    if (pending.reattach) {
        warning(std::format("ks-engine refused the ring in slot {} again: {}", pending.slot,
                            error.text));
        settle_restart();
        return true;
    }
    Client* const client = find_client(pending.client);
    if (client == nullptr) {
        warning(std::format("ks-engine refused a ring: {}", error.text));
        return true;
    }
    client->opening = false;
    warning(std::format("refused client '{}' a ring: {}", client->name, error.text));
    send_to_client(*client,
                   error_message(pending.client_request, ipc::ErrorCode::Unavailable, error.text));
    return true;
}

bool Supervisor::detach_refused(std::uint32_t id, const ipc::msg::Error& error) {
    const auto found = std::ranges::find(detaches_, id, &PendingDetach::request);
    if (found == detaches_.end()) {
        return false;
    }
    warning(std::format("ks-engine refused to detach the ring in slot {}: {}", found->slot,
                        error.text));
    detaches_.erase(found);
    return true;
}

void Supervisor::detach_ring(std::uint32_t slot, ipc::Fd segment) {
    const std::uint32_t request = next_request();
    detaches_.push_back(
        PendingDetach{.request = request, .slot = slot, .segment = std::move(segment)});
    send_to_engine(ipc::Message{.request_id = request, .body = ipc::msg::Detach{.slot = slot}});
}

void Supervisor::engine_failed(std::string_view why) {
    engine_.reset();
    if (phase_ == Phase::Stopping || phase_ == Phase::Terminating) {
        // It's on its way out: wait for it.
        return;
    }
    if (had_ready_ || may_start_clean()) {
        // A session is running, or one was restored: kill it, and carry on
        // with a new engine when it's been reaped (requirement 1), or a clean
        // one (specs/session-journal/spec.md requirement 27).
        error(std::format("ks-engine's connection {}; killing it", why));
        ::kill(engine_pid_, SIGKILL);
        return;
    }
    error(std::format("ks-engine's connection {}; stopping it", why));
    if (phase_ == Phase::Starting) {
        forced_status_ = kExitStartFailed;
    }
    ::kill(engine_pid_, SIGTERM);
    phase_ = Phase::Terminating;
    deadline_ = Clock::now() + kEngineStopTimeout;
}

void Supervisor::accept_clients() {
    for (;;) {
        std::expected<std::optional<ipc::Fd>, std::error_code> accepted =
            listener_->accept(::geteuid());
        if (!accepted) {
            if (accepted.error() == std::errc::permission_denied) {
                warning("refused a connection from another user");
                continue;
            }
            warning(std::format("can't accept a connection: {}", accepted.error().message()));
            return;
        }
        std::optional<ipc::Fd>& socket = *accepted;
        if (!socket) {
            return;
        }
        if (clients_.size() >= kMaxConnections) {
            warning(std::format("refused a connection: {} are open already", kMaxConnections));
            continue;
        }
        clients_.push_back(Client{.connection = ipc::Connection{std::move(*socket)},
                                  .id = next_client_++,
                                  .welcomed = false,
                                  .name = {},
                                  .stops = {},
                                  .ring = nullptr,
                                  .opening = false,
                                  .files = {},
                                  .dropped = false});
    }
}

void Supervisor::handle_client(Client& client, short events) {
    if ((events & POLLOUT) != 0 && !client.connection.flush()) {
        drop(client, "couldn't be written to");
        return;
    }
    while (!client.dropped) {
        std::expected<std::optional<ipc::ReceivedFrame>, ipc::ConnectionFailure> received =
            client.connection.receive();
        if (!received) {
            switch (received.error().error) {
            case ipc::ConnectionError::BadFrame:
                refuse_and_drop(client, 0, "a bad frame");
                return;
            case ipc::ConnectionError::Closed:
                drop(client, "closed its connection", ipc::LogLevel::Info);
                return;
            default:
                drop(client, "closed its connection mid-message");
                return;
            }
        }
        std::optional<ipc::ReceivedFrame>& frame = *received;
        if (!frame) {
            return;
        }
        const std::expected<ipc::Message, ipc::MessageError> message = ipc::decode(frame->frame);
        if (!message) {
            refuse_and_drop(client, frame->frame.request_id, "a message that doesn't decode");
            return;
        }
        handle_client_message(client, *message, frame->fds);
    }
}

void Supervisor::handle_client_message(Client& client, const ipc::Message& message,
                                       std::vector<ipc::Fd>& fds) {
    const std::uint32_t id = message.request_id;
    if (const auto* const hello = std::get_if<ipc::msg::Hello>(&message.body)) {
        if (client.welcomed || stopping()) {
            send_to_client(client,
                           error_message(id, ipc::ErrorCode::NotSupported,
                                         client.welcomed ? "Hello was already said" : "stopping"));
            return;
        }
        client.welcomed = true;
        client.name = hello->name;
        info(std::format("client '{}' said Hello", client.name));
        const std::array<int, 1> state{state_.get()};
        send_to_client(client, ipc::Message{.request_id = id, .body = ipc::msg::Welcome{}}, state);
        return;
    }
    if (!client.welcomed) {
        refuse_and_drop(client, id, "the first message must be Hello");
        return;
    }
    if (std::holds_alternative<ipc::msg::Ping>(message.body)) {
        send_to_client(client, ipc::Message{.request_id = id, .body = ipc::msg::Pong{}});
    } else if (std::holds_alternative<ipc::msg::Stop>(message.body)) {
        client.stops.push_back(id);
        begin_stop(std::format("client '{}' asked", client.name));
    } else if (std::holds_alternative<ipc::msg::OpenRing>(message.body)) {
        open_ring(client, id);
    } else if (std::holds_alternative<ipc::msg::OpenRecording>(message.body)) {
        open_recording(client, id);
    } else if (const auto* const load = std::get_if<ipc::msg::LoadFile>(&message.body)) {
        load_file(client, id, *load);
    } else if (const auto* const unload = std::get_if<ipc::msg::UnloadDeck>(&message.body)) {
        unload_deck(client, id, *unload);
    } else if (std::holds_alternative<ipc::msg::ReadFile>(message.body)) {
        read_file(client, id, fds, false);
    } else if (std::holds_alternative<ipc::msg::AnalyzeFile>(message.body)) {
        read_file(client, id, fds, true);
    } else if (std::holds_alternative<ipc::msg::WatchDecks>(message.body)) {
        watch_decks(client, id);
    } else if (std::holds_alternative<ipc::msg::AttachUi>(message.body)) {
        attach_ui(client, id);
    } else if (const auto* const show = std::get_if<ipc::msg::ShowUi>(&message.body)) {
        show_ui(client, id, show->token);
    } else if (const auto* const error = std::get_if<ipc::msg::Error>(&message.body)) {
        warning(std::format("client '{}' reported an error: {}", client.name, error->text));
    } else if (!ui_answered(client, message)) {
        send_to_client(client,
                       error_message(id, ipc::ErrorCode::NotSupported, "not from a client"));
    }
}

void Supervisor::send_to_client(Client& client, const ipc::Message& message,
                                std::span<const int> fds) {
    if (client.dropped) {
        return;
    }
    const std::expected<ipc::Frame, ipc::MessageError> frame = ipc::encode(message);
    if (!frame) {
        return;
    }
    if (!client.connection.send(*frame, fds)) {
        drop(client, "isn't reading its messages");
        return;
    }
    if (!client.connection.flush()) {
        drop(client, "couldn't be written to");
    }
}

void Supervisor::refuse_and_drop(Client& client, std::uint32_t request_id, std::string why) {
    const std::string reason = std::format("sent {}", why);
    send_to_client(client, error_message(request_id, ipc::ErrorCode::BadMessage, std::move(why)));
    drop(client, reason);
}

void Supervisor::drop(Client& client, std::string_view why, ipc::LogLevel level) {
    if (client.dropped) {
        return;
    }
    client.dropped = true;
    report(level, client.name.empty()
                      ? std::format("dropped a client: it {}", why)
                      : std::format("dropped client '{}': it {}", client.name, why));
    // A ring being opened is detached when the engine's answer comes
    // (ring_attached()).
    if (client.ring) {
        // A new engine that hasn't said Ready has no ring to detach; it gets
        // none of a dropped client's.
        if (!restarting_ || phase_ != Phase::Starting) {
            detach_ring(client.ring->slot, std::move(client.ring->segment));
        }
        client.ring.reset();
    }
    drop_library_jobs(client.id);
    if (client.id == ui_.client) {
        // Its own has kUiStartTimeout to attach again, unless it has ended.
        ui_.client = 0;
        ui_.client_pid = 0;
        ui_.ping_id = 0;
        ui_.waited = {};
        // What it was asked to show is refused at the next watch_ui(): doing
        // it here could drop other clients.
        ui_.lost = true;
    }
}

void Supervisor::begin_stop(std::string_view why) {
    if (phase_ == Phase::Stopping || phase_ == Phase::Terminating) {
        return;
    }
    info(std::format("stopping: {}", why));
    for (const std::unique_ptr<Load>& load : loads_) {
        refuse_load(*load, ipc::ErrorCode::NotSupported, "stopping");
        // A stopped worker ends its track where it got to, and the engine
        // would move a deck past that point back to it, for the journal's
        // last write to record: a worker whose track the engine holds, or may,
        // goes on until the engine has exited (specs/track-loading/spec.md
        // requirement 18).
        if (load->engine != EngineHold::Holds && load->engine != EngineHold::Waiting) {
            signal_worker(*load, SIGTERM);
        }
    }
    stop_library_jobs();
    listener_.reset();
    // A replacement engine that's still starting hasn't read its socket: its
    // stop signal ends it (specs/engine-restart/spec.md requirement 9).
    const bool starting_again = had_ready_ && phase_ == Phase::Starting && engine_pid_ > 0;
    phase_ = Phase::Stopping;
    deadline_ = Clock::now() + kEngineStopTimeout;
    // First, but without waiting for it.
    tell_ui_to_stop();
    send_to_engine(ipc::Message{.request_id = next_request(), .body = ipc::msg::Stop{}});
    if (starting_again) {
        ::kill(engine_pid_, SIGTERM);
    }
}

std::optional<int> Supervisor::deadline_passed() {
    if (!deadline_ || Clock::now() < *deadline_) {
        return std::nullopt;
    }
    switch (phase_) {
    case Phase::Restoring:
        for (std::size_t deck = 0; deck < kJournalDecks; ++deck) {
            const RestoreDeck& restoring = std::span{restore_.decks}[deck];
            if (restoring.status != RestoreStatus::Probing) {
                continue;
            }
            give_up(deck,
                    std::format("it wasn't probed within {} s", kRestoreProbeTimeout.count()));
            if (Load* const load = find_load(restoring.track_id)) {
                load->answered = true;
                close_worker(*load, {}, true);
            }
        }
        return finish_restore();
    case Phase::Starting:
        error(std::format("ks-engine didn't report ready within {} ms; killing it",
                          ready_timeout().count()));
        kill_engine();
        if (!had_ready_) {
            if (may_start_clean()) {
                return start_clean(
                    std::format("didn't report ready within {} ms", ready_timeout().count()));
            }
            return kExitStartFailed;
        }
        return engine_gone();
    case Phase::Stopping:
    case Phase::Terminating:
        error(std::format("ks-engine didn't stop within {} s; killing it",
                          kEngineStopTimeout.count()));
        kill_engine();
        return forced_status_.value_or(kExitEngineFailed);
    case Phase::Running:
        break;
    }
    deadline_.reset();
    return std::nullopt;
}

void Supervisor::kill_engine() {
    if (engine_pid_ <= 0) {
        return;
    }
    ::kill(engine_pid_, SIGKILL);
    int status = 0;
    while (::waitpid(engine_pid_, &status, 0) == -1 && errno == EINTR) {
    }
    engine_pid_ = 0;
    drain_engine_log();
}

void Supervisor::flush_clients() {
    const Clock::time_point deadline = Clock::now() + kClientFlushTimeout;
    for (;;) {
        std::vector<pollfd> polled;
        for (const Client& client : clients_) {
            if (!client.dropped && client.connection.has_queued()) {
                polled.push_back(
                    {.fd = client.connection.socket(), .events = POLLOUT, .revents = 0});
            }
        }
        if (polled.empty() || Clock::now() >= deadline) {
            return;
        }
        static_cast<void>(
            ::poll(polled.data(), static_cast<nfds_t>(polled.size()), poll_timeout(deadline)));
        for (Client& client : clients_) {
            if (!client.dropped && client.connection.has_queued() && !client.connection.flush()) {
                client.dropped = true;
            }
        }
    }
}

// ---- The session journal (specs/session-journal/spec.md) ---------------------------

namespace {

/// A position or cue point as a journal may hold it: finite, from 0 to
/// kMaxTrackFrames; 0 if it isn't finite (requirement 9).
double journal_frames(double frames) {
    return std::isfinite(frames)
               ? std::clamp(frames, 0.0, static_cast<double>(ipc::kMaxTrackFrames))
               : 0.0;
}

double journal_rate(double rate) {
    return std::isfinite(rate) ? std::clamp(rate, -ipc::kMaxDeckRate, ipc::kMaxDeckRate) : 1.0;
}

double real_of(std::uint64_t code) {
    return std::bit_cast<double>(code);
}

/// A MixerState's settings, as a journal holds them; nothing if a side isn't
/// a side's code.
std::optional<JournalMixer> journal_mixer(const ipc::MixerState& block) {
    JournalMixer mixer;
    for (std::size_t i = 0; i < kJournalDecks; ++i) {
        const ipc::ChannelState& from = std::span{block.channels}[i];
        JournalChannel& to = std::span{mixer.channels}[i];
        to.trim_db = real_of(from.trim_db);
        to.fader = real_of(from.fader);
        switch (from.side) {
        case 0:
            to.side = JournalSide::A;
            break;
        case 1:
            to.side = JournalSide::B;
            break;
        case 2:
            to.side = JournalSide::Thru;
            break;
        default:
            return std::nullopt;
        }
        to.cue = from.cue != 0;
    }
    mixer.crossfader = real_of(block.crossfader);
    mixer.crossfader_transition = real_of(block.crossfader_transition);
    mixer.main_level_db = real_of(block.main_level_db);
    mixer.headphone_level_db = real_of(block.headphone_level_db);
    mixer.cue_mix = real_of(block.cue_mix);
    mixer.bus_main = static_cast<std::uint32_t>(std::min<std::uint64_t>(block.bus_main, 1'000));
    mixer.bus_cue = static_cast<std::uint32_t>(std::min<std::uint64_t>(block.bus_cue, 1'000));
    return mixer;
}

/// `journal` with its time left out, to tell whether anything else changed
/// (requirement 10).
Journal timeless(Journal journal) {
    journal.time = 0;
    return journal;
}

} // namespace

void Supervisor::start_journal() {
    if (state_dir_.empty() || !state_locked_) {
        return;
    }
    journal_.writer = JournalWriter::start(state_dir_, options_->journal_stall_after);
    if (!journal_.writer) {
        warning(std::format("can't start the session journal's writer; the session won't be saved "
                            "in {}",
                            journal_file().string()));
        return;
    }
    journal_.boot = boot_id();
    journal_.next = Clock::now();
}

std::optional<JournalEntry> Supervisor::journal_entry(const ipc::DeckState& block) const {
    if (block.heartbeat == 0 || (block.flags & ipc::kDeckLoaded) == 0 || block.track_id == 0) {
        return std::nullopt;
    }
    const auto load = std::ranges::find(loads_, block.track_id,
                                        [](const std::unique_ptr<Load>& l) { return l->track_id; });
    if (load == loads_.end()) {
        return std::nullopt;
    }
    const auto valid_rate = [](std::uint64_t rate) {
        return rate >= ipc::kMinTrackRate && rate <= ipc::kMaxTrackRate;
    };
    std::uint64_t rate = block.track_sample_rate;
    if (!valid_rate(rate) && (*load)->probed) {
        rate = (*load)->probed->sample_rate;
    }
    if (!valid_rate(rate)) {
        return std::nullopt;
    }
    return JournalEntry{.path = (*load)->path,
                        .size = (*load)->file_size,
                        .modified = (*load)->file_modified,
                        .sample_rate = static_cast<std::uint32_t>(rate),
                        .position = journal_frames(real_of(block.position)),
                        .rate = journal_rate(real_of(block.rate)),
                        .cue = journal_frames(real_of(block.cue)),
                        .playing = (block.flags & ipc::kDeckPlaying) != 0};
}

ipc::EngineState* Supervisor::engine_state() {
    if (!watch_.state_view) {
        std::expected<ipc::Region, ipc::MapFailure> region =
            ipc::Region::map(state_.get(), ipc::SegmentKind::EngineState,
                             ipc::kEngineStateLayoutVersion, ipc::Access::ReadOnly);
        if (!region) {
            return nullptr;
        }
        watch_.state_view = std::make_unique<ipc::Region>(std::move(*region));
    }
    // at() checks against the size of the supervisor's own mapping.
    return watch_.state_view->at<ipc::EngineState>(ipc::kSegmentHeaderSize);
}

void Supervisor::record_journal(bool last) {
    if (!journal_.writer) {
        return;
    }
    const Clock::time_point now = Clock::now();
    if (!last) {
        if (phase_ != Phase::Running || restarting_ || engine_pid_ <= 0 || now < journal_.next) {
            return;
        }
        journal_.next = now + journal_interval();
    }
    ipc::EngineState* const state = engine_state();
    if (state == nullptr) {
        return;
    }

    Journal journal = journal_.handed.value_or(Journal{});
    journal.boot = journal_.boot;
    journal.engine = static_cast<std::int32_t>(journal_.engine);
    // The segment is new at launch: a heartbeat means that this launch's
    // engine has rendered (requirement 16).
    const std::optional<ipc::EngineStatus> status =
        ipc::SeqlockReader<ipc::EngineStatus>{state->status}.try_read(1'000);
    if (!status || status->heartbeat == 0) {
        return;
    }
    journal.time = std::max<std::int64_t>(std::bit_cast<std::int64_t>(status->host_time), 0);
    for (std::size_t i = 0; i < kJournalDecks; ++i) {
        // A deck that can't be read is left as it was last time.
        if (const std::optional<ipc::DeckState> block =
                ipc::SeqlockReader<ipc::DeckState>{std::span{state->decks}[i]}.try_read(1'000)) {
            std::optional<JournalEntry> entry = journal_entry(*block);
            std::span{journal.decks}[i] = entry ? std::move(entry) : std::span{carried_}[i];
        }
    }
    if (const std::optional<ipc::MixerState> mixer =
            ipc::SeqlockReader<ipc::MixerState>{state->mixer}.try_read(1'000);
        mixer && mixer->heartbeat != 0) {
        // Settings that aren't valid leave the last valid ones.
        if (const std::optional<JournalMixer> settings = journal_mixer(*mixer)) {
            Journal candidate;
            candidate.mixer = *settings;
            if (allowed(candidate)) {
                journal.mixer = *settings;
            }
        }
    }
    if (!allowed(journal)) {
        return;
    }
    const bool changed = !journal_.handed || timeless(*journal_.handed) != timeless(journal);
    if (changed || journal_.failing || last) {
        journal_.writer->submit(format(journal));
    }
    journal_.handed = std::move(journal);
}

void Supervisor::check_journal() {
    if (!journal_.writer) {
        return;
    }
    const std::optional<JournalWriter::Result> result = journal_.writer->take_result();
    if (!result) {
        return;
    }
    if (result->error && !journal_.failing) {
        journal_.failing = true;
        warning(std::format("can't write the session journal {}: {}; the session isn't being saved",
                            journal_file().string(), result->error->message()));
    } else if (!result->error && journal_.failing) {
        journal_.failing = false;
        info(std::format("the session journal {} is being written again", journal_file().string()));
    }
}

void Supervisor::finish_journal() {
    if (!journal_.writer) {
        return;
    }
    record_journal(true);
    if (!journal_.writer->wait_idle(Clock::now() + kJournalExitTimeout)) {
        warning(std::format("the session journal {} wasn't written: its last write didn't finish "
                            "in {} s",
                            journal_file().string(), kJournalExitTimeout.count()));
    } else {
        check_journal();
    }
    journal_.writer.reset();
}

// ---- Restoring the session (specs/session-journal/spec.md) -------------------------

int Supervisor::begin_restore() {
    std::optional<Journal> journal = read_session_journal();
    if (!journal) {
        return start_without_session();
    }
    if (std::ranges::none_of(journal->decks, [](const auto& e) { return e.has_value(); }) &&
        journal->mixer == JournalMixer{}) {
        info(std::format("the session journal {} has nothing to restore", journal_file().string()));
        return start_without_session();
    }
    info(std::format("restoring the session from {}", journal_file().string()));
    restore_ = Restore{};
    for (std::size_t deck = 0; deck < kJournalDecks; ++deck) {
        if (std::optional<JournalEntry>& entry = std::span{journal->decks}[deck]) {
            RestoreDeck& restoring = std::span{restore_.decks}[deck];
            restoring.status = RestoreStatus::Probing;
            restoring.entry = std::exchange(entry, std::nullopt).value_or(JournalEntry{});
        }
    }
    restore_.journal = std::move(*journal);
    phase_ = Phase::Restoring;
    for (std::size_t deck = 0; deck < kJournalDecks; ++deck) {
        if (std::span{restore_.decks}[deck].status == RestoreStatus::Probing) {
            restore_entry(deck);
        }
    }
    return settle_restore().value_or(kExitOk);
}

int Supervisor::start_without_session() {
    if (const std::expected<void, std::string> started = spawn_engine(false); !started) {
        error(started.error());
        return kExitStartFailed;
    }
    return kExitOk;
}

std::optional<Journal> Supervisor::read_session_journal() {
    if (state_dir_.empty()) {
        return std::nullopt;
    }
    if (options_->new_session) {
        info("--new-session: the session isn't restored");
        return std::nullopt;
    }
    const std::filesystem::path path = journal_file();
    const auto refuse = [&](std::string_view why) {
        warning(std::format("can't restore the session: {}; it starts with empty decks", why));
    };
    const auto system_error = [](int code) {
        return std::error_code{code, std::system_category()}.message();
    };
    int fd = -1;
    for (;;) {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg): open() is variadic
        fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
        if (fd != -1 || errno != EINTR) {
            break;
        }
    }
    if (fd == -1) {
        const int failed = errno;
        if (failed == ENOENT) {
            info("no session to restore");
        } else if (failed == ELOOP) {
            refuse(std::format("{} isn't a regular file", path.string()));
        } else {
            refuse(std::format("can't read {}: {}", path.string(), system_error(failed)));
        }
        return std::nullopt;
    }
    const ipc::Fd file{fd};
    struct stat status{};
    if (::fstat(file.get(), &status) != 0 || !S_ISREG(status.st_mode)) {
        refuse(std::format("{} isn't a regular file", path.string()));
        return std::nullopt;
    }
    // One byte more than parse() takes, so that it refuses a longer journal.
    std::vector<std::byte> text(kMaxJournalSize + 1);
    std::size_t size = 0;
    while (size < text.size()) {
        const std::span<std::byte> rest = std::span{text}.subspan(size);
        const ssize_t got = ::read(file.get(), rest.data(), rest.size());
        if (got == -1 && errno == EINTR) {
            continue;
        }
        if (got == -1) {
            refuse(std::format("can't read {}: {}", path.string(), system_error(errno)));
            return std::nullopt;
        }
        if (got == 0) {
            break;
        }
        size += static_cast<std::size_t>(got);
    }
    std::expected<Journal, std::string> journal = parse(std::span{text}.first(size));
    if (journal) {
        return std::move(*journal);
    }
    // Kept for a look, so that the new session doesn't overwrite it; only with
    // the lock, since renaming is writing (requirement 8).
    const std::filesystem::path rejected = state_dir_ / kRejectedJournalName;
    std::string kept = "it's left where it is";
    if (state_locked_) {
        std::error_code renamed;
        std::filesystem::rename(path, rejected, renamed);
        kept = renamed
                   ? std::format("it can't be kept as {}: {}", rejected.string(), renamed.message())
                   : std::format("it's kept as {}", rejected.string());
    }
    refuse(std::format("{} is refused: {}; {}", path.string(), journal.error(), kept));
    return std::nullopt;
}

void Supervisor::restore_entry(std::size_t deck) {
    RestoreDeck& restoring = std::span{restore_.decks}[deck];
    std::expected<ipc::Fd, std::string> file = open_track_file(restoring.entry.path);
    if (!file) {
        give_up(deck, file.error());
        return;
    }
    auto load = std::make_unique<Load>();
    std::tie(load->file_size, load->file_modified) = file_facts(file->get());
    load->deck = static_cast<std::uint32_t>(deck);
    load->path = restoring.entry.path;
    load->restored = true;
    open_worker_log();
    if (const std::expected<void, std::string> started = start_worker(*load); !started) {
        give_up(deck, "can't start ks-worker: " + started.error());
        return;
    }
    // In deck order, from the session's counter (requirement 21).
    load->track_id = next_track_++;
    restoring.track_id = load->track_id;
    std::span{latest_}[deck] = load->track_id;
    info(std::format("started ks-worker (process {}) for track {}", load->worker_pid,
                     load->track_id));
    if (!deadline_) {
        deadline_ = Clock::now() + kRestoreProbeTimeout;
    }
    const std::array<int, 1> fds{file->get()};
    send_to_worker(*load, ipc::Message{.request_id = kProbeRequest, .body = ipc::msg::Probe{}},
                   fds);
    loads_.push_back(std::move(load));
}

void Supervisor::restore_probed(Load& load, const ipc::msg::Probed& probed) {
    RestoreDeck& restoring = std::span{restore_.decks}[load.deck];
    if (phase_ != Phase::Restoring || restoring.track_id != load.track_id ||
        restoring.status != RestoreStatus::Probing) {
        // Given up on already.
        close_worker(load, {}, true);
        return;
    }
    if (const std::expected<void, TrackRefusal> created = create_track(load, probed); !created) {
        refuse_load(load, created.error().code, created.error().why);
        close_worker(load);
        return;
    }
    // The engine starts with the track before the worker has written to it,
    // and takes its rate from the header (specs/engine-restart/spec.md
    // requirement 5): the worker stores the same one.
    ipc::TrackWriter{load.mapping->bytes()}.start(probed.sample_rate);
    load.answered = true;
    load.engine = EngineHold::Holds;
    load.decode_sent = true;
    const std::array<int, 1> fds{load.segment.get()};
    send_to_worker(load,
                   ipc::Message{.request_id = kDecodeRequest,
                                .body = ipc::msg::Decode{.max_frames = ipc::kMaxTrackFrames}},
                   fds);
    restoring.status = RestoreStatus::Restored;
}

void Supervisor::give_up(std::size_t deck, std::string_view why) {
    RestoreDeck& restoring = std::span{restore_.decks}[deck];
    restoring.status = RestoreStatus::GivenUp;
    JournalEntry entry = restoring.entry;
    entry.playing = false;
    warning(std::format("deck {}: can't restore {}: {}; it's kept in the session journal", deck + 1,
                        entry.path, why));
    std::span{carried_}[deck] = std::move(entry);
}

void Supervisor::give_up(const Load& load, std::string_view why) {
    const RestoreDeck& restoring = std::span{restore_.decks}[load.deck];
    if (phase_ == Phase::Restoring && restoring.track_id == load.track_id &&
        restoring.status == RestoreStatus::Probing) {
        give_up(load.deck, why);
    }
}

std::optional<int> Supervisor::settle_restore() {
    if (phase_ != Phase::Restoring ||
        std::ranges::any_of(restore_.decks, [](const RestoreDeck& deck) {
            return deck.status == RestoreStatus::Probing;
        })) {
        return std::nullopt;
    }
    return finish_restore();
}

Load* Supervisor::find_load(std::uint64_t track_id) {
    const auto found =
        std::ranges::find(loads_, track_id, [](const auto& load) { return load->track_id; });
    return found == loads_.end() ? nullptr : found->get();
}

std::optional<int> Supervisor::finish_restore() {
    Journal journal = std::move(restore_.journal);
    const std::array<RestoreDeck, kJournalDecks> decks = std::move(restore_.decks);
    restore_ = Restore{};
    deadline_.reset();

    // An orphan's decks played on after its supervisor died, while the
    // journal stood still (requirement 26).
    double played_on = 0.0;
    const std::optional<std::string> boot = boot_id();
    if (stopped_orphan_ && journal.boot.has_value() && journal.boot == boot &&
        journal.engine == stopped_orphan_->pid) {
        const std::int64_t stopped = std::chrono::duration_cast<std::chrono::nanoseconds>(
                                         stopped_orphan_->at.time_since_epoch())
                                         .count();
        played_on = static_cast<double>(std::max<std::int64_t>(stopped - journal.time, 0)) / 1e9;
        info(std::format("the engine from an earlier session played on for {:.3f} s after the "
                         "journal was written: its playing decks move on by that",
                         played_on));
    }

    std::array<std::uint64_t, kJournalDecks> track_ids{};
    for (std::size_t deck = 0; deck < kJournalDecks; ++deck) {
        const RestoreDeck& restoring = std::span{decks}[deck];
        const Load* const load =
            restoring.status == RestoreStatus::Restored ? find_load(restoring.track_id) : nullptr;
        if (load == nullptr || !load->probed) {
            continue;
        }
        const std::uint32_t rate = load->probed.value_or(ipc::msg::Probed{}).sample_rate;
        JournalEntry entry = restoring.entry;
        if (load->file_size != entry.size || load->file_modified != entry.modified ||
            rate != entry.sample_rate) {
            // Positions in the old file may not mean anything in the new one
            // (requirement 23).
            warning(std::format("deck {}: {} has changed since the session journal was written; "
                                "it's restored at its start",
                                deck + 1, entry.path));
            entry.size = load->file_size;
            entry.modified = load->file_modified;
            entry.sample_rate = rate;
            entry.position = 0.0;
            entry.cue = 0.0;
        } else if (entry.playing) {
            entry.position = std::clamp(entry.position + (entry.rate * rate * played_on), 0.0,
                                        static_cast<double>(ipc::kMaxTrackFrames));
        }
        entry.playing = false;
        info(std::format("deck {}: restored {} at {:.3f} s", deck + 1, entry.path,
                         entry.position / rate));
        std::span{track_ids}[deck] = load->track_id;
        std::span{journal.decks}[deck] = entry;
        std::span{restored_}[deck] = std::move(entry);
    }

    // With nothing to restore, the segment stays zero-filled (requirement 25).
    if (std::ranges::any_of(track_ids, [](std::uint64_t id) { return id != 0; }) ||
        journal.mixer != JournalMixer{}) {
        if (write_resume_slot(resume_state(journal, track_ids, 1, Clock::now()))) {
            restored_session_ = true;
        } else {
            warning("can't write the resume slot: the session starts with empty decks");
            for (std::size_t deck = 0; deck < kJournalDecks; ++deck) {
                if (std::optional<JournalEntry>& entry = std::span{restored_}[deck]) {
                    std::span{carried_}[deck] = std::exchange(entry, std::nullopt);
                }
            }
        }
    }
    phase_ = Phase::Starting;
    if (const std::expected<void, std::string> started = spawn_engine(false); !started) {
        error(started.error());
        return kExitStartFailed;
    }
    return std::nullopt;
}

bool Supervisor::write_resume_slot(const ipc::ResumeState& slot) {
    std::expected<ipc::Region, ipc::MapFailure> region =
        ipc::Region::map(state_.get(), ipc::SegmentKind::EngineState,
                         ipc::kEngineStateLayoutVersion, ipc::Access::ReadWrite);
    if (!region) {
        return false;
    }
    // at() checks against the size of the supervisor's own mapping.
    auto* const state = region->at<ipc::EngineState>(ipc::kSegmentHeaderSize);
    if (state == nullptr) {
        return false;
    }
    ipc::SeqlockWriter<ipc::ResumeState>{
        std::span{state->resume}[static_cast<std::size_t>(slot.generation % ipc::kResumeSlots)]}
        .write(slot);
    return true;
}

std::optional<int> Supervisor::start_clean(std::string_view how) {
    started_clean_ = true;
    warning(std::format("ks-engine {} with the restored session; starting it clean, with empty "
                        "decks",
                        how));
    for (const std::unique_ptr<Load>& load : loads_) {
        if (load->restored && load->engine == EngineHold::Holds) {
            load->engine = EngineHold::Done;
            signal_worker(*load, SIGTERM);
        }
    }
    for (std::size_t deck = 0; deck < kJournalDecks; ++deck) {
        if (std::optional<JournalEntry>& entry = std::span{restored_}[deck]) {
            std::span{carried_}[deck] = std::exchange(entry, std::nullopt);
        }
    }
    wipe_state();
    phase_ = Phase::Starting;
    if (const std::expected<void, std::string> started = spawn_engine(true); !started) {
        error(started.error());
        return kExitStartFailed;
    }
    return std::nullopt;
}

// ---- Keeping the machine awake (specs/health-checks/spec.md, step 10b) --------------

int Supervisor::open_keep_awake() {
    std::optional<std::pair<ipc::Fd, ipc::Fd>> pipe = cloexec_pipe();
    if (!pipe) {
        error(std::format("can't create the keep-awake pipe: {}",
                          std::error_code{errno, std::system_category()}.message()));
        return kExitStartFailed;
    }
    awake_.read = std::move(pipe->first);
    awake_.write = std::move(pipe->second);
    return kExitOk;
}

bool Supervisor::deck_loaded() {
    if (std::ranges::any_of(loads_, [](const std::unique_ptr<Load>& load) {
            return load->engine == EngineHold::Waiting || load->engine == EngineHold::Holds;
        })) {
        return true;
    }
    ipc::EngineState* const state = engine_state();
    if (state == nullptr) {
        return false;
    }
    for (auto& slot : state->decks) {
        const std::optional<ipc::DeckState> deck =
            ipc::SeqlockReader<ipc::DeckState>{slot}.try_read(1'000);
        // A deck that can't be read counts as loaded: the machine stays awake.
        if (!deck || (deck->heartbeat != 0 && (deck->flags & ipc::kDeckLoaded) != 0)) {
            return true;
        }
    }
    return false;
}

void Supervisor::keep_awake() {
    drain_inhibitor_error();
    const Clock::time_point now = Clock::now();
    // While an engine restarts, or the session stops, what was wanted stays
    // wanted.
    if (phase_ == Phase::Running && !restarting_) {
        if (deck_loaded()) {
            awake_.wanted = true;
            awake_.release_at.reset();
        } else if (awake_.wanted && !awake_.release_at) {
            awake_.release_at = now + kAwakeGrace;
        } else if (awake_.release_at && now >= *awake_.release_at) {
            awake_.wanted = false;
            awake_.release_at.reset();
        }
    }

    if (!awake_.wanted) {
        awake_.retry_at.reset();
        if (awake_.pid > 0) {
            info("no deck is loaded: letting the machine sleep");
            stop_inhibitor();
        }
    } else if (awake_.pid <= 0 && phase_ != Phase::Stopping && phase_ != Phase::Terminating &&
               (!awake_.retry_at || now >= *awake_.retry_at)) {
        awake_.retry_at.reset();
        start_inhibitor();
    } else if (awake_.pid > 0 && awake_.warned && now - awake_.started >= kInhibitorSettle) {
        awake_.warned = false;
        info("keeping the machine awake again");
    }
    tell_keep_awake();
}

void Supervisor::start_inhibitor() {
    std::filesystem::path program;
    std::vector<std::string> args;
#ifdef __APPLE__
    program = "/usr/bin/caffeinate";
    args = {"-i", "-d", "cat"};
#else
    program = "systemd-inhibit";
    args = {"--what=sleep:idle", "--who=kool_spin", "--why=A deck is loaded", "--mode=block",
            "cat"};
    if (!options_->inhibit_command) {
        std::optional<std::filesystem::path> found = find_on_path("systemd-inhibit");
        if (!found) {
            inhibitor_failed("can't start systemd-inhibit: it isn't on PATH");
            return;
        }
        program = std::move(*found);
    }
#endif
    if (options_->inhibit_command) {
        program = *options_->inhibit_command;
    }

    std::optional<std::pair<ipc::Fd, ipc::Fd>> error_pipe = cloexec_pipe();
    const ipc::Fd null{::open("/dev/null", O_WRONLY | O_CLOEXEC)}; // NOLINT(*-vararg)
    if (!error_pipe || !null.valid() || !set_nonblocking_cloexec(error_pipe->first.get())) {
        inhibitor_failed(std::format("can't start {}: {}", program.string(),
                                     std::error_code{errno, std::system_category()}.message()));
        return;
    }
    const std::expected<pid_t, std::error_code> pid =
        spawn(program, args, {},
              Stdio{.in = awake_.read.get(), .out = null.get(), .err = error_pipe->second.get()});
    if (!pid) {
        inhibitor_failed(
            std::format("can't start {}: {}", program.string(), pid.error().message()));
        return;
    }
    awake_.pid = *pid;
    awake_.started = Clock::now();
    awake_.error = std::move(error_pipe->first);
    awake_.error_text.clear();
    info(std::format("keeping the machine awake while a deck is loaded: started {} (process {})",
                     program.string(), *pid));
}

void Supervisor::stop_inhibitor() {
    if (awake_.pid <= 0) {
        return;
    }
    const pid_t pid = std::exchange(awake_.pid, 0);
    ::kill(-pid, SIGTERM);
    const Clock::time_point deadline = Clock::now() + std::chrono::seconds{1};
    int status = 0;
    for (;;) {
        const pid_t reaped = ::waitpid(pid, &status, WNOHANG);
        if (reaped == pid || (reaped == -1 && errno != EINTR)) {
            break;
        }
        if (Clock::now() >= deadline) {
            ::kill(-pid, SIGKILL);
            while (::waitpid(pid, &status, 0) == -1 && errno == EINTR) {
            }
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds{2});
    }
    // Whatever else is left in its group, such as its cat, goes too.
    ::kill(-pid, SIGKILL);
    awake_.error.reset();
    awake_.error_text.clear();
}

void Supervisor::reap_inhibitor() {
    if (awake_.pid <= 0) {
        return;
    }
    int status = 0;
    pid_t reaped = ::waitpid(awake_.pid, &status, WNOHANG);
    while (reaped == -1 && errno == EINTR) {
        reaped = ::waitpid(awake_.pid, &status, WNOHANG);
    }
    if (reaped != awake_.pid) {
        return;
    }
    const pid_t pid = std::exchange(awake_.pid, 0);
    // What's left of its group, such as its cat.
    ::kill(-pid, SIGKILL);
    drain_inhibitor_error();
    const std::string said = first_line(awake_.error_text);
    awake_.error.reset();
    awake_.error_text.clear();
    const std::string program = options_->inhibit_command.value_or(kInhibitorName).string();
    std::string why = std::format("{} {}", program, how_it_ended(status));
    if (!said.empty()) {
        why += ": " + said;
    }
    inhibitor_failed(why);
}

void Supervisor::inhibitor_failed(std::string_view why) {
    if (!awake_.warned) {
        warning(std::format("can't keep the machine awake: {}; trying again every {} s while a "
                            "deck is loaded",
                            why, kInhibitorRetry.count()));
        awake_.warned = true;
    }
    awake_.retry_at = Clock::now() + kInhibitorRetry;
    tell_keep_awake();
}

void Supervisor::drain_inhibitor_error() {
    if (!awake_.error.valid()) {
        return;
    }
    std::array<char, 512> buffer{};
    for (;;) {
        const ssize_t got = ::read(awake_.error.get(), buffer.data(), buffer.size());
        if (got > 0) {
            const std::size_t room =
                kInhibitorErrorSize - std::min(kInhibitorErrorSize, awake_.error_text.size());
            awake_.error_text.append(buffer.data(), std::min(room, static_cast<std::size_t>(got)));
            continue;
        }
        if (got == -1 && errno == EINTR) {
            continue;
        }
        if (got == 0) {
            // Every write end has closed.
            awake_.error.reset();
        }
        return;
    }
}

ipc::msg::KeepAwakeState Supervisor::awake_state() const noexcept {
    return awake_.pid > 0 ? ipc::msg::KeepAwakeState::Blocked
                          : ipc::msg::KeepAwakeState::NotBlocked;
}

void Supervisor::tell_keep_awake() {
    const ipc::msg::KeepAwakeState state = awake_state();
    if (phase_ != Phase::Running || !engine_) {
        return;
    }
    // After a Ready, always; otherwise on a change.
    if (state == awake_.told && !std::exchange(awake_.tell_next, false)) {
        return;
    }
    awake_.told = state;
    send_to_engine(ipc::Message{.request_id = 0, .body = ipc::msg::KeepAwake{.state = state}});
}

std::optional<Clock::time_point> Supervisor::awake_deadline() const {
    std::optional<Clock::time_point> next = awake_.release_at;
    if (awake_.wanted && awake_.pid <= 0 && awake_.retry_at) {
        next = next ? std::min(*next, *awake_.retry_at) : awake_.retry_at;
    }
    if (awake_.pid > 0 && awake_.warned) {
        const Clock::time_point settled = awake_.started + kInhibitorSettle;
        next = next ? std::min(*next, settled) : settled;
    }
    return next;
}

// ---- Loading tracks (specs/track-loading/spec.md) -----------------------------------

int Supervisor::prepare_loading() {
    if (options_->worker) {
        worker_path_ = *options_->worker;
    } else if (std::expected<std::filesystem::path, std::error_code> found =
                   default_worker_path()) {
        worker_path_ = std::move(*found);
    } else {
        error(std::format("can't find ks-worker: {}", found.error().message()));
        return kExitStartFailed;
    }
    if (!is_executable_file(worker_path_)) {
        error(std::format("can't use {} as ks-worker: it isn't an executable file",
                          worker_path_.string()));
        return kExitStartFailed;
    }

    if (options_->track_memory_mib) {
        budget_ = *options_->track_memory_mib * kMib;
    } else {
        const long pages = ::sysconf(_SC_PHYS_PAGES);
        const long page_size = ::sysconf(_SC_PAGESIZE);
        if (pages <= 0 || page_size <= 0) {
            error("can't read the size of physical memory for the track memory budget");
            return kExitStartFailed;
        }
        const std::uint64_t physical =
            static_cast<std::uint64_t>(pages) * static_cast<std::uint64_t>(page_size);
        budget_ = physical / 2 / kMib * kMib;
    }
    info(std::format("track memory budget: {} MiB", budget_ / kMib));

    library_.pool = options_->library_workers
                        ? std::size_t{*options_->library_workers}
                        : default_library_workers(::sysconf(_SC_NPROCESSORS_ONLN));
    info(std::format("library jobs: up to {} at once", library_.pool));
    return kExitOk;
}

void Supervisor::load_file(Client& client, std::uint32_t id, const ipc::msg::LoadFile& request) {
    info(std::format("client '{}' asked to load {} on deck {}", client.name, request.path,
                     request.deck + 1));
    const auto refuse = [&](ipc::ErrorCode code, const std::string& why) {
        warning(
            std::format("refused client '{}' a load of {}: {}", client.name, request.path, why));
        send_to_client(client, error_message(id, code, why));
    };
    if (restarting_ && !stopping()) {
        refuse(ipc::ErrorCode::Unavailable, "ks-engine is restarting");
        return;
    }
    if (phase_ != Phase::Running) {
        refuse(ipc::ErrorCode::NotSupported, "stopping");
        return;
    }
    if (running_workers() >= kMaxWorkers) {
        refuse(ipc::ErrorCode::Unavailable,
               std::format("{} files are being decoded already", kMaxWorkers));
        return;
    }
    std::expected<ipc::Fd, std::string> file = open_track_file(request.path);
    if (!file) {
        refuse(ipc::ErrorCode::Refused, file.error());
        return;
    }

    auto load = std::make_unique<Load>();
    std::tie(load->file_size, load->file_modified) = file_facts(file->get());
    load->deck = request.deck;
    load->path = request.path;
    load->client = client.id;
    load->client_name = client.name;
    load->client_request = id;
    open_worker_log();
    if (const std::expected<void, std::string> started = start_worker(*load); !started) {
        refuse(ipc::ErrorCode::Unavailable, "can't start ks-worker: " + started.error());
        return;
    }
    load->track_id = next_track_++;
    std::span{latest_}[load->deck] = load->track_id;
    // The journal records the new load from now on (specs/session-journal/
    // spec.md requirement 24).
    std::span{carried_}[load->deck].reset();
    info(std::format("started ks-worker (process {}) for track {}", load->worker_pid,
                     load->track_id));
    const std::array<int, 1> fds{file->get()};
    send_to_worker(*load, ipc::Message{.request_id = kProbeRequest, .body = ipc::msg::Probe{}},
                   fds);
    // The worker has its own copy of the file now; the supervisor's closes.
    loads_.push_back(std::move(load));
}

std::expected<void, std::string> Supervisor::start_worker(WorkerProcess& worker, bool library) {
    std::expected<ipc::Fd, std::error_code> segment =
        factory_->create(ipc::SegmentKind::Log, ipc::kLogLayoutVersion, ipc::kLogSegmentSize);
    if (!segment) {
        return std::unexpected{"can't create its log segment: " + segment.error().message()};
    }
    std::expected<ipc::Region, ipc::MapFailure> region = ipc::Region::map(
        segment->get(), ipc::SegmentKind::Log, ipc::kLogLayoutVersion, ipc::Access::ReadWrite);
    if (!region) {
        return std::unexpected{std::string{"can't map its log segment"}};
    }
    auto* const ring = region->at<ipc::LogSegment>(ipc::kSegmentHeaderSize);
    if (ring == nullptr) {
        return std::unexpected{std::string{"its log segment is too small"}};
    }
    std::expected<std::pair<ipc::Fd, ipc::Fd>, std::error_code> pair = ipc::socket_pair();
    if (!pair || !set_nonblocking_cloexec(pair->first.get())) {
        return std::unexpected{std::string{"can't create its socket"}};
    }
    std::vector<std::string> args{"--supervisor-fd", "3", "--log-fd", "4"};
    if (library) {
        args.emplace_back("--library");
    }
    const std::array<Inherit, 2> fds{Inherit{.parent = pair->second.get(), .child = 3},
                                     Inherit{.parent = segment->get(), .child = 4}};
    const std::expected<pid_t, std::error_code> pid = spawn(worker_path_, args, fds);
    if (!pid) {
        return std::unexpected{pid.error().message()};
    }
    worker.worker_pid = *pid;
    worker.worker = std::make_unique<ipc::Connection>(std::move(pair->first));
    worker.log_segment = std::move(*segment);
    worker.log_region = std::make_unique<ipc::Region>(std::move(*region));
    worker.log_reader = std::make_unique<ipc::LogReader>(*ring);
    return {};
}

void Supervisor::refuse_load(Load& load, ipc::ErrorCode code, const std::string& why) {
    if (load.answered) {
        return;
    }
    load.answered = true;
    if (load.restored) {
        give_up(load, why);
        return;
    }
    warning(std::format("refused client '{}' a load of {}: {}", load.client_name, load.path, why));
    if (Client* const client = find_client(load.client)) {
        send_to_client(*client, error_message(load.client_request, code, why));
    }
}

void Supervisor::handle_worker(Load& load, short events) {
    if ((events & POLLOUT) != 0 && load.worker && !load.worker->flush()) {
        close_worker(load, "couldn't be written to", true);
        return;
    }
    while (load.worker) {
        std::expected<std::optional<ipc::ReceivedFrame>, ipc::ConnectionFailure> received =
            load.worker->receive();
        if (!received) {
            if (received.error().error == ipc::ConnectionError::BadFrame) {
                send_to_worker(load, error_message(0, ipc::ErrorCode::BadMessage, "a bad frame"));
                close_worker(load, "sent a bad frame", true);
            } else {
                // It has exited, or is about to: reaping it does the rest.
                close_worker(load);
            }
            return;
        }
        const std::optional<ipc::ReceivedFrame>& frame = *received;
        if (!frame) {
            return;
        }
        const std::expected<ipc::Message, ipc::MessageError> message = ipc::decode(frame->frame);
        if (!message) {
            send_to_worker(load, error_message(frame->frame.request_id, ipc::ErrorCode::BadMessage,
                                               "a message that doesn't decode"));
            close_worker(load, "sent a message that doesn't decode", true);
            return;
        }
        handle_worker_message(load, *message);
    }
}

void Supervisor::handle_worker_message(Load& load, const ipc::Message& message) {
    const std::uint32_t id = message.request_id;
    if (std::holds_alternative<ipc::msg::Ping>(message.body)) {
        send_to_worker(load, ipc::Message{.request_id = id, .body = ipc::msg::Pong{}});
    } else if (const auto* const error = std::get_if<ipc::msg::Error>(&message.body)) {
        if (!load.probed && !load.answered && error->code == ipc::ErrorCode::Refused) {
            refuse_load(load, ipc::ErrorCode::Refused, error->text);
        } else {
            warning(std::format("track {}: ks-worker reported an error: {}", load.track_id,
                                error->text));
        }
    } else if (const auto* const probed_file = std::get_if<ipc::msg::Probed>(&message.body);
               probed_file != nullptr && id == kProbeRequest && !load.probed) {
        probed(load, *probed_file);
    } else if (const auto* const decoded_track = std::get_if<ipc::msg::Decoded>(&message.body);
               decoded_track != nullptr && id == kDecodeRequest && load.decode_sent &&
               !load.decode_ended) {
        decoded(load, *decoded_track);
    } else {
        send_to_worker(load, error_message(id, ipc::ErrorCode::NotSupported, "not now"));
    }
}

void Supervisor::probed(Load& load, const ipc::msg::Probed& probed) {
    load.probed = probed;
    if (stopping() || load.worker_pid == 0) {
        // Stopping, and its client has had its answer; or the worker has
        // ended, and this was among its last messages (worker_ended()): no
        // one would decode the track.
        close_worker(load);
        return;
    }
    if (load.restored) {
        restore_probed(load, probed);
        return;
    }
    if (std::span{latest_}[load.deck] != load.track_id) {
        const bool unloaded = std::span{latest_}[load.deck] == kUnloaded;
        refuse_load(load, ipc::ErrorCode::Refused,
                    unloaded ? std::format("deck {} was unloaded", load.deck + 1)
                             : std::format("a later load for deck {} replaced it", load.deck + 1));
        close_worker(load);
        return;
    }
    if (const std::expected<void, TrackRefusal> created = create_track(load, probed); !created) {
        refuse_load(load, created.error().code, created.error().why);
        close_worker(load);
        return;
    }

    // The engine and the worker get the segment at the same time.
    const std::array<int, 1> fds{load.segment.get()};
    load.engine = EngineHold::Waiting;
    load.engine_request = next_request();
    send_to_engine(ipc::Message{.request_id = load.engine_request,
                                .body = ipc::msg::LoadTrack{.track_id = load.track_id,
                                                            .deck = load.deck,
                                                            .sample_rate = probed.sample_rate}},
                   fds);
    load.decode_sent = true;
    send_to_worker(load,
                   ipc::Message{.request_id = kDecodeRequest,
                                .body = ipc::msg::Decode{.max_frames = ipc::kMaxTrackFrames}},
                   fds);
}

std::expected<void, Supervisor::TrackRefusal>
Supervisor::create_track(Load& load, const ipc::msg::Probed& probed) {
    const std::uint64_t frames =
        probed.estimated_frames != 0 ? probed.estimated_frames : ipc::kMaxTrackFrames;
    const std::uint64_t needed = frames * ipc::kTrackFrameSize;
    const std::uint64_t used = in_use();
    if (used + needed > budget_) {
        return std::unexpected{TrackRefusal{
            .code = ipc::ErrorCode::Refused,
            .why = std::format("the track needs {} MiB of track memory, and {} MiB of the {} MiB "
                               "budget is in use",
                               mib_up(needed), mib_up(used), budget_ / kMib)}};
    }
    std::expected<ipc::Fd, std::error_code> segment =
        factory_->create(ipc::SegmentKind::Track, ipc::kTrackLayoutVersion, ipc::kTrackSegmentSize);
    if (!segment) {
        return std::unexpected{
            TrackRefusal{.code = ipc::ErrorCode::Unavailable,
                         .why = "can't create a track segment: " + segment.error().message()}};
    }
    std::expected<ipc::Region, ipc::MapFailure> mapping = ipc::Region::map(
        segment->get(), ipc::SegmentKind::Track, ipc::kTrackLayoutVersion, ipc::Access::ReadWrite);
    if (!mapping) {
        return std::unexpected{TrackRefusal{.code = ipc::ErrorCode::Unavailable,
                                            .why = "can't map the track segment"}};
    }
    load.segment = std::move(*segment);
    load.mapping = std::make_unique<ipc::Region>(std::move(*mapping));
    load.reserved = needed;
    return {};
}

void Supervisor::decoding_ended(Load& load, std::uint64_t frames, ipc::TrackStatus status) {
    load.decode_ended = true;
    load.reserved = frames * ipc::kTrackFrameSize;
    load.ended =
        ipc::msg::DecodeEnded{.track_id = load.track_id, .frames = frames, .status = status};
    notify_decode_ended(load);
}

void Supervisor::notify_decode_ended(Load& load) {
    if (load.notified || !load.file_loaded || !load.ended) {
        return;
    }
    load.notified = true;
    if (Client* const client = find_client(load.client)) {
        send_to_client(*client, ipc::Message{.request_id = 0, .body = *load.ended});
    }
}

void Supervisor::unload_deck(Client& client, std::uint32_t id,
                             const ipc::msg::UnloadDeck& request) {
    info(std::format("client '{}' asked to unload deck {}", client.name, request.deck + 1));
    if (refuse_while_restarting(client, id)) {
        return;
    }
    if (phase_ != Phase::Running) {
        send_to_client(client, error_message(id, ipc::ErrorCode::NotSupported, "stopping"));
        return;
    }
    // A load that is still probing must not put its track on the deck later.
    std::span{latest_}[request.deck] = kUnloaded;
    std::span{carried_}[request.deck].reset();
    const std::uint32_t request_id = next_request();
    unloads_.push_back(PendingUnload{.request = request_id,
                                     .client = client.id,
                                     .client_request = id,
                                     .deck = request.deck,
                                     .last_track = next_track_ - 1});
    send_to_engine(ipc::Message{.request_id = request_id, .body = request});
}

bool Supervisor::deck_unloaded(std::uint32_t id) {
    const auto found = std::ranges::find(unloads_, id, &PendingUnload::request);
    if (found == unloads_.end()) {
        return false;
    }
    const PendingUnload pending = *found;
    unloads_.erase(found);
    for (const std::unique_ptr<Load>& load : loads_) {
        if (load->deck == pending.deck && load->track_id <= pending.last_track) {
            load->unloaded = true;
        }
    }
    if (Client* const client = find_client(pending.client)) {
        send_to_client(*client, ipc::Message{.request_id = pending.client_request,
                                             .body = ipc::msg::DeckUnloaded{}});
    }
    return true;
}

bool Supervisor::unload_refused(std::uint32_t id, const ipc::msg::Error& error) {
    const auto found = std::ranges::find(unloads_, id, &PendingUnload::request);
    if (found == unloads_.end()) {
        return false;
    }
    const PendingUnload pending = *found;
    unloads_.erase(found);
    warning(std::format("ks-engine refused to unload deck {}: {}", pending.deck + 1, error.text));
    if (Client* const client = find_client(pending.client)) {
        send_to_client(*client, error_message(pending.client_request, ipc::ErrorCode::Unavailable,
                                              error.text));
    }
    return true;
}

void Supervisor::decoded(Load& load, const ipc::msg::Decoded& decoded) {
    decoding_ended(load, decoded.frames, decoded.status);
    switch (decoded.status) {
    case ipc::TrackStatus::Complete:
        info(std::format("track {} decoded: {} frames", load.track_id, decoded.frames));
        return;
    case ipc::TrackStatus::Truncated:
        warning(std::format("track {} was truncated at {} frames", load.track_id, decoded.frames));
        return;
    case ipc::TrackStatus::Failed:
    case ipc::TrackStatus::Decoding:
        break;
    }
    warning(std::format("track {} failed after {} frames", load.track_id, decoded.frames));
}

void Supervisor::send_to_worker(Load& load, const ipc::Message& message, std::span<const int> fds) {
    if (!load.worker) {
        return;
    }
    const std::expected<ipc::Frame, ipc::MessageError> frame = ipc::encode(message);
    if (!frame || !load.worker->send(*frame, fds) || !load.worker->flush()) {
        close_worker(load, "couldn't be written to", true);
    }
}

void Supervisor::close_worker(Load& load, std::string_view why, bool stop) {
    if (!load.worker) {
        return;
    }
    if (!why.empty()) {
        warning(std::format("track {}: ks-worker {}; closing its connection", load.track_id, why));
    }
    load.worker.reset();
    if (stop) {
        signal_worker(load, SIGTERM);
    }
}

void Supervisor::signal_worker(const WorkerProcess& worker, int signal) {
    if (worker.worker_pid > 0) {
        ::kill(worker.worker_pid, signal);
    }
}

bool Supervisor::track_loaded(std::uint32_t id) {
    const auto found = std::ranges::find_if(loads_, [id](const std::unique_ptr<Load>& load) {
        return load->engine == EngineHold::Waiting && load->engine_request == id;
    });
    if (found == loads_.end()) {
        return false;
    }
    Load& load = **found;
    load.engine = EngineHold::Holds;
    info(std::format("track {} loaded on deck {}", load.track_id, load.deck + 1));
    if (load.answered || !load.probed) {
        return true;
    }
    load.answered = true;
    if (Client* const client = find_client(load.client)) {
        send_to_client(*client,
                       ipc::Message{.request_id = load.client_request,
                                    .body = ipc::msg::FileLoaded{
                                        .track_id = load.track_id,
                                        .sample_rate = load.probed->sample_rate,
                                        .estimated_frames = load.probed->estimated_frames}});
        load.file_loaded = true;
        // Decoding may have ended before the engine answered.
        notify_decode_ended(load);
    }
    return true;
}

bool Supervisor::load_track_refused(std::uint32_t id, const ipc::msg::Error& error) {
    const auto found = std::ranges::find_if(loads_, [id](const std::unique_ptr<Load>& load) {
        return load->engine == EngineHold::Waiting && load->engine_request == id;
    });
    if (found == loads_.end()) {
        return false;
    }
    Load& load = **found;
    load.engine = EngineHold::Done;
    refuse_load(load, ipc::ErrorCode::Unavailable, error.text);
    // Nothing will play what it decodes.
    signal_worker(load, SIGTERM);
    return true;
}

bool Supervisor::track_released(std::uint64_t track_id) {
    const auto found = std::ranges::find_if(loads_, [track_id](const std::unique_ptr<Load>& load) {
        return load->track_id == track_id && load->engine == EngineHold::Holds;
    });
    if (found == loads_.end()) {
        return false;
    }
    Load& load = **found;
    load.engine = EngineHold::Done;
    info(std::format("track {} released", track_id));
    // A worker still decoding stops; the segment closes once it has ended.
    signal_worker(load, SIGTERM);
    return true;
}

void Supervisor::reap_workers() {
    for (const std::unique_ptr<Load>& load : loads_) {
        if (const std::optional<int> status = reap(*load)) {
            worker_ended(*load, *status);
        }
    }
    for (const std::unique_ptr<LibraryJob>& job : library_.started) {
        if (const std::optional<int> status = reap(*job)) {
            library_worker_ended(*job, *status);
        }
    }
}

std::optional<int> Supervisor::reap(const WorkerProcess& worker) {
    if (worker.worker_pid <= 0) {
        return std::nullopt;
    }
    int status = 0;
    pid_t reaped = ::waitpid(worker.worker_pid, &status, WNOHANG);
    while (reaped == -1 && errno == EINTR) {
        reaped = ::waitpid(worker.worker_pid, &status, WNOHANG);
    }
    return reaped == worker.worker_pid ? std::optional{status} : std::nullopt;
}

int Supervisor::kill_and_reap(const WorkerProcess& worker) {
    ::kill(worker.worker_pid, SIGKILL);
    int status = 0;
    while (::waitpid(worker.worker_pid, &status, 0) == -1 && errno == EINTR) {
    }
    return status;
}

void Supervisor::worker_ended(Load& load, int status) {
    const std::string how = how_it_ended(status);
    load.worker_pid = 0;
    // Its last lines, then its log segment closes.
    drain_worker_log(load);
    close_worker_log(load);
    // Its last messages: one sent just before it exited, such as a refusal,
    // may still be unread, since signals are handled before sockets in a
    // pass of the poll loop. Once they're read, the connection closes.
    if (load.worker) {
        handle_worker(load, POLLIN);
    }
    close_worker(load);
    if (!load.probed) {
        refuse_load(load, ipc::ErrorCode::Refused,
                    std::format("ks-worker {} before it probed the file", how));
    } else if (!load.decode_sent) {
        refuse_load(load, ipc::ErrorCode::Refused,
                    std::format("ks-worker {} before it decoded the file", how));
    }
    if (load.decode_sent && load.mapping) {
        finish_track(load, how);
    }
}

void Supervisor::finish_track(Load& load, std::string_view how) {
    auto* const header = load.mapping->at<ipc::TrackHeader>(ipc::kSegmentHeaderSize);
    if (header == nullptr || !load.probed) {
        return;
    }
    const std::uint64_t capacity = std::min<std::uint64_t>(
        (load.mapping->bytes().size() - ipc::kTrackSamplesOffset) / ipc::kTrackFrameSize,
        ipc::kMaxTrackFrames);
    const std::expected<ipc::TrackProgress, ipc::TrackHeaderError> progress =
        ipc::read_track(*header, capacity);
    if (progress && progress->complete) {
        // The worker finished it itself, if without a Decoded.
        if (!load.decode_ended) {
            decoding_ended(load, progress->frames, progress->status);
        }
        return;
    }
    const std::uint64_t frames = progress ? progress->frames : 0;
    ipc::TrackWriter writer{load.mapping->bytes()};
    writer.start(load.probed->sample_rate);
    writer.finish(ipc::TrackStatus::Failed, frames);
    decoding_ended(load, frames, ipc::TrackStatus::Failed);
    error(std::format("track {}: ks-worker {} without finishing the track; it ends at frame {}",
                      load.track_id, how, frames));
}

void Supervisor::drain_worker_logs() {
    for (const std::unique_ptr<Load>& load : loads_) {
        drain_worker_log(*load);
    }
    for (const std::unique_ptr<LibraryJob>& job : library_.started) {
        drain_library_log(*job);
    }
}

void Supervisor::drain_worker_log(Load& load) {
    const std::string prefix = std::format("track {}: ", load.track_id);
    const auto write = [this](ipc::LogLevel level, std::uint64_t time, std::string_view text) {
        worker_line(level, time, text);
    };
    if (drain_log_ring(load, prefix, write)) {
        error(prefix + std::string{kCorruptWorkerLog});
    }
}

bool Supervisor::drain_log_ring(WorkerProcess& worker, std::string_view prefix,
                                const LineWriter& write) {
    if (!worker.log_reader || worker.log_reader->corrupt()) {
        return false;
    }
    for (std::size_t i = 0; i < ipc::kLogRingCapacity; ++i) {
        const std::optional<ipc::LogRecord> record = worker.log_reader->next();
        if (!record) {
            break;
        }
        std::string text{prefix};
        // The record is a copy; validate it before using any of it, as
        // format_log_record() does.
        const bool valid = record->level >= static_cast<std::uint64_t>(ipc::LogLevel::Error) &&
                           record->level <= static_cast<std::uint64_t>(ipc::LogLevel::Info) &&
                           record->length <= ipc::kLogTextSize &&
                           (record->flags & ~ipc::kLogTruncated) == 0;
        if (!valid) {
            write(ipc::LogLevel::Warning, record->time, text + "[invalid log record]");
            continue;
        }
        const std::span<const std::uint8_t> bytes =
            std::span{record->text}.first(static_cast<std::size_t>(record->length));
        text.append(bytes.begin(), bytes.end());
        if ((record->flags & ipc::kLogTruncated) != 0) {
            text += "…";
        }
        write(static_cast<ipc::LogLevel>(record->level), record->time, text);
    }
    if (worker.log_reader->corrupt()) {
        write(ipc::LogLevel::Error, steady_now_ns(),
              std::format("{}{}", prefix, kCorruptWorkerLog));
        return true;
    }
    if (const std::uint64_t dropped = worker.log_reader->take_dropped(); dropped > 0) {
        write(ipc::LogLevel::Warning, steady_now_ns(),
              std::format("{}{} {} dropped because its log ring was full", prefix, dropped,
                          dropped == 1 ? "line was" : "lines were"));
    }
    return false;
}

void Supervisor::close_worker_log(WorkerProcess& worker) noexcept {
    worker.log_reader.reset();
    worker.log_region.reset();
    worker.log_segment.reset();
}

void Supervisor::worker_line(ipc::LogLevel level, std::uint64_t time, std::string_view text) {
    if (worker_log_ && !worker_log_->error()) {
        static_cast<void>(worker_log_->write(time, level, text));
        const std::optional<std::error_code> failed = worker_log_->error();
        if (!failed) {
            return;
        }
        error(std::format("ks-worker.log failed: {}; the workers' lines go to standard error",
                          failed->message()));
    }
    *err_ << "ks-worker: " << ipc::format_log_line(clock_, time, level, text) << '\n' << std::flush;
}

void Supervisor::open_worker_log() {
    if (worker_log_tried_ || session_.empty()) {
        return;
    }
    worker_log_tried_ = true;
    const std::filesystem::path file = session_ / "ks-worker.log";
    std::expected<LogFile, std::error_code> log = LogFile::create(file, "ks-worker", clock_);
    if (!log) {
        warning(std::format("can't create {}: {}; the workers' lines go to standard error",
                            file.string(), log.error().message()));
        return;
    }
    worker_log_ = std::make_unique<LogFile>(std::move(*log));
}

void Supervisor::stop_workers(Clock::time_point deadline) {
    for (const std::unique_ptr<Load>& load : loads_) {
        signal_worker(*load, SIGTERM);
    }
    stop_library_jobs();
    for (;;) {
        reap_workers();
        if (running_workers() + running_library_workers() == 0 || Clock::now() >= deadline) {
            break;
        }
        static_cast<void>(::poll(nullptr, 0, 10));
    }
    for (const std::unique_ptr<Load>& load : loads_) {
        if (load->worker_pid > 0) {
            worker_ended(*load, kill_and_reap(*load));
        }
    }
    for (const std::unique_ptr<LibraryJob>& job : library_.started) {
        if (job->worker_pid > 0) {
            library_worker_ended(*job, kill_and_reap(*job));
        }
    }
}

std::size_t Supervisor::running_workers() const {
    return static_cast<std::size_t>(std::ranges::count_if(
        loads_, [](const std::unique_ptr<Load>& load) { return load->worker_pid > 0; }));
}

std::size_t Supervisor::running_library_workers() const {
    return static_cast<std::size_t>(
        std::ranges::count_if(library_.started, [](const std::unique_ptr<LibraryJob>& job) {
            return job->worker_pid > 0;
        }));
}

// ---- Library jobs (specs/library-jobs/spec.md) ---------------------------------------

void Supervisor::read_file(Client& client, std::uint32_t id, std::vector<ipc::Fd>& fds,
                           bool analysis) {
    const auto refuse = [&](ipc::ErrorCode code, std::string why) {
        send_to_client(client, error_message(id, code, std::move(why)));
    };
    if (stopping()) {
        refuse(ipc::ErrorCode::NotSupported, "stopping");
        return;
    }
    // decode() checked the count; the connection delivers what it says.
    if (fds.size() != 1 || !is_read_only(fds.front().get())) {
        refuse(ipc::ErrorCode::Refused, "the file isn't open for reading only");
        return;
    }
    if (unanswered_library_jobs(client.id) >= ipc::kMaxClientLibraryJobs) {
        refuse(ipc::ErrorCode::Unavailable,
               std::format("{} files are waiting for this client already",
                           ipc::kMaxClientLibraryJobs));
        return;
    }
    if (unanswered_library_jobs() >= kMaxLibraryJobs) {
        refuse(ipc::ErrorCode::Unavailable,
               std::format("{} files are waiting already", kMaxLibraryJobs));
        return;
    }
    auto job = std::make_unique<LibraryJob>();
    job->number = library_.next_number++;
    job->client = client.id;
    job->client_name = client.name;
    job->client_request = id;
    job->analysis = analysis;
    job->file = std::move(fds.front());
    library_.queue.push_back(std::move(job));
}

void Supervisor::run_library_jobs() {
    time_library_jobs();
    if (!library_.queue.empty()) {
        const std::size_t limit = library_limit();
        std::size_t running = running_library_workers();
        while (running < limit && !library_.queue.empty()) {
            std::unique_ptr<LibraryJob> job = std::move(library_.queue.front());
            library_.queue.pop_front();
            if (start_library_job(*job)) {
                library_.started.push_back(std::move(job));
                ++running;
            }
        }
    }
    std::erase_if(library_.started,
                  [](const std::unique_ptr<LibraryJob>& job) { return job->worker_pid == 0; });
    summarize_library_jobs();
}

void Supervisor::time_library_jobs() {
    const Clock::duration passed = library_.clock.pass(Clock::now());
    for (const std::unique_ptr<LibraryJob>& job : library_.started) {
        job->ran += passed;
        // A worker that has answered, or whose client has gone, and doesn't
        // exit holds its place in the pool no longer than any other.
        const Clock::duration timeout = library_job_timeout(*job);
        if (job->worker_pid > 0 && !job->killed && job->ran >= timeout) {
            kill_library_job(*job, std::format("ks-worker didn't finish within {} s",
                                               std::chrono::duration<double>(timeout).count()));
        }
    }
}

std::size_t Supervisor::library_limit() const {
    EngineActivity activity = EngineActivity::Idle;
    if (stopping()) {
        activity = EngineActivity::Stopping;
    } else if (restarting_) {
        activity = EngineActivity::Restarting;
    } else if (any_deck_playing()) {
        activity = EngineActivity::Playing;
    }
    return library_worker_limit(activity, library_.pool);
}

bool Supervisor::start_library_job(LibraryJob& job) {
    job.path = path_of(job.file.get());
    if (job.analysis) {
        // Its own segment, for the beats and the waveform
        // (specs/analysis-job/spec.md requirement 13).
        std::expected<ipc::Fd, std::error_code> segment = factory_->create(
            ipc::SegmentKind::Analysis, ipc::kAnalysisLayoutVersion, ipc::kAnalysisSegmentSize);
        if (!segment) {
            fail_library_job(job, ipc::ErrorCode::Unavailable,
                             "can't create the analysis segment: " + segment.error().message());
            return false;
        }
        job.segment = std::move(*segment);
    }
    open_worker_log();
    if (const std::expected<void, std::string> started = start_worker(job, true); !started) {
        fail_library_job(job, ipc::ErrorCode::Unavailable,
                         "can't start ks-worker: " + started.error());
        return false;
    }
    // The Pong says whether the worker got as far as the file
    // (library_worker_ended()).
    send_to_library_worker(
        job, ipc::Message{.request_id = kLibraryPingRequest, .body = ipc::msg::Ping{}});
    if (job.analysis) {
        const std::array<int, 2> fds{job.file.get(), job.segment.get()};
        send_to_library_worker(
            job, ipc::Message{.request_id = kJobRequest, .body = ipc::msg::Analyze{}}, fds);
    } else {
        const std::array<int, 1> fds{job.file.get()};
        send_to_library_worker(
            job, ipc::Message{.request_id = kJobRequest, .body = ipc::msg::ReadFile{}}, fds);
    }
    // The worker, or its connection's queue, has a copy of its own now.
    job.file.reset();
    return true;
}

std::vector<LibraryJob*> Supervisor::poll_library_workers(std::vector<pollfd>& polled) const {
    std::vector<LibraryJob*> jobs;
    for (const std::unique_ptr<LibraryJob>& job : library_.started) {
        if (job->worker) {
            const int events = job->worker->has_queued() ? POLLIN | POLLOUT : POLLIN;
            polled.push_back(
                {.fd = job->worker->socket(), .events = static_cast<short>(events), .revents = 0});
            jobs.push_back(job.get());
        }
    }
    return jobs;
}

void Supervisor::handle_library_workers(std::span<LibraryJob* const> jobs,
                                        std::span<const pollfd> polled) {
    for (std::size_t i = 0; i < jobs.size() && i < polled.size(); ++i) {
        if (polled[i].revents != 0) {
            handle_library_worker(*jobs[i], polled[i].revents);
        }
    }
}

void Supervisor::handle_library_worker(LibraryJob& job, short events) {
    if ((events & POLLOUT) != 0 && job.worker) {
        flush_library_worker(job);
    }
    while (job.worker) {
        std::expected<std::optional<ipc::ReceivedFrame>, ipc::ConnectionFailure> received =
            job.worker->receive();
        if (!received) {
            if (received.error().error == ipc::ConnectionError::BadFrame) {
                kill_library_job(job, "ks-worker sent a bad frame");
            }
            // Otherwise it has exited, or is about to: reaping it does the
            // rest.
            job.worker.reset();
            return;
        }
        const std::optional<ipc::ReceivedFrame>& frame = *received;
        if (!frame) {
            return;
        }
        const std::expected<ipc::Message, ipc::MessageError> message = ipc::decode(frame->frame);
        if (!message) {
            kill_library_job(job, "ks-worker sent a message that doesn't decode");
            return;
        }
        handle_library_message(job, *message);
    }
}

void Supervisor::handle_library_message(LibraryJob& job, const ipc::Message& message) {
    const std::uint32_t id = message.request_id;
    if (std::holds_alternative<ipc::msg::Pong>(message.body)) {
        job.ponged = job.ponged || id == kLibraryPingRequest;
    } else if (std::holds_alternative<ipc::msg::Ping>(message.body)) {
        send_to_library_worker(job, ipc::Message{.request_id = id, .body = ipc::msg::Pong{}});
    } else if (const auto* const read = std::get_if<ipc::msg::FileRead>(&message.body);
               read != nullptr && id == kJobRequest && !job.analysis) {
        answer_library_job(job, *read);
    } else if (const auto* const analyzed = std::get_if<ipc::msg::Analyzed>(&message.body);
               analyzed != nullptr && id == kJobRequest && job.analysis) {
        // Passed on once the worker has been reaped (library_worker_ended()).
        // The connection stays open meanwhile: closing it would tell the
        // worker that no one wants its answer.
        if (!job.analyzed) {
            job.analyzed = analyzed->analysis;
        }
    } else if (const auto* const error = std::get_if<ipc::msg::Error>(&message.body)) {
        // The worker's own refusal is the client's to report.
        if (id == kJobRequest && !job.analyzed &&
            (error->code == ipc::ErrorCode::Refused ||
             error->code == ipc::ErrorCode::Unavailable)) {
            answer_library_job(job, *error);
        } else {
            kill_library_job(job, "ks-worker sent an unexpected error: " + error->text);
        }
    } else {
        send_to_library_worker(job, error_message(id, ipc::ErrorCode::NotSupported, "not now"));
    }
}

void Supervisor::send_to_library_worker(LibraryJob& job, const ipc::Message& message,
                                        std::span<const int> fds) {
    if (!job.worker) {
        return;
    }
    const std::expected<ipc::Frame, ipc::MessageError> frame = ipc::encode(message);
    if (!frame || !job.worker->send(*frame, fds)) {
        // It can't be given its job, or doesn't read: SIGTERM ends it, and
        // reaping it answers the client.
        job.worker.reset();
        signal_worker(job, SIGTERM);
        return;
    }
    flush_library_worker(job);
}

void Supervisor::flush_library_worker(LibraryJob& job) {
    if (const std::expected<void, std::error_code> flushed = job.worker->flush(); !flushed) {
        // The worker has exited, or is about to. What it sent before that is
        // still there to be read, so the connection stays open:
        // handle_library_worker() reads it to its end.
    }
}

void Supervisor::library_worker_ended(LibraryJob& job, int status) {
    job.worker_pid = 0;
    drain_library_log(job);
    close_worker_log(job);
    // Its last messages, as for a load's worker (worker_ended()).
    if (job.worker) {
        handle_library_worker(job, POLLIN);
    }
    job.worker.reset();
    if (job.answered) {
        return;
    }
    if (job.analyzed) {
        // Nothing can write the segment now (specs/analysis-job/spec.md
        // requirement 13).
        answer_library_job(job, ipc::msg::FileAnalyzed{.analysis = *job.analyzed});
        return;
    }
    const std::string how = how_it_ended(status);
    const std::string_view work = job.analysis ? "analyzed" : "read";
    // Without an answer, it exits with status 0 only when it's told to stop, as
    // when the user logs out, or loses its connection.
    const bool told_to_stop = WIFEXITED(status) && WEXITSTATUS(status) == 0;
    if (told_to_stop) {
        fail_library_job(job, ipc::ErrorCode::Unavailable,
                         std::format("ks-worker was stopped before it had {} the file", work));
    } else if (job.ponged) {
        fail_library_job(job, ipc::ErrorCode::Refused,
                         std::format("ks-worker {} while it {} the file", how,
                                     job.analysis ? "analyzed" : "read"));
    } else {
        // It never got as far as the file, which may be fine.
        fail_library_job(job, ipc::ErrorCode::Unavailable,
                         std::format("ks-worker {} before it {} the file", how,
                                     job.analysis ? "analyzed" : "read"));
    }
}

template <typename Body>
void Supervisor::answer_library_job(LibraryJob& job, Body body) {
    job.worker.reset();
    if (job.answered) {
        return;
    }
    job.answered = true;
    // The segment goes to the client with a FileAnalyzed, and nowhere with
    // anything else.
    const ipc::Fd segment = std::move(job.segment);
    if constexpr (std::is_same_v<Body, ipc::msg::FileRead>) {
        ++library_.read;
    } else if constexpr (std::is_same_v<Body, ipc::msg::FileAnalyzed>) {
        ++library_.analyzed;
    } else if (body.code == ipc::ErrorCode::Refused) {
        ++library_.refused;
    } else if (body.code == ipc::ErrorCode::Unavailable) {
        ++library_.unavailable;
    }
    if (Client* const client = find_client(job.client)) {
        const ipc::Message message{.request_id = job.client_request, .body = std::move(body)};
        if constexpr (std::is_same_v<Body, ipc::msg::FileAnalyzed>) {
            const std::array<int, 1> fds{segment.get()};
            send_to_client(*client, message, fds);
        } else {
            send_to_client(*client, message);
        }
    }
}

void Supervisor::fail_library_job(LibraryJob& job, ipc::ErrorCode code, const std::string& why) {
    if (job.answered) {
        return;
    }
    if (may_log(job)) {
        warning(std::format("library job {} for client '{}' failed: {}{}", job.number,
                            job.client_name, why,
                            job.path.empty() ? std::string{} : std::format(" ({})", job.path)));
    }
    answer_library_job(job,
                       ipc::msg::Error{.code = code, .text = clipped(why, ipc::kMaxErrorTextSize)});
}

void Supervisor::kill_library_job(LibraryJob& job, const std::string& why) {
    fail_library_job(job, ipc::ErrorCode::Refused, why);
    job.killed = true;
    job.worker.reset();
    signal_worker(job, SIGKILL);
}

void Supervisor::stop_library_jobs() {
    const ipc::msg::Error stopping{.code = ipc::ErrorCode::NotSupported, .text = "stopping"};
    for (const std::unique_ptr<LibraryJob>& job : library_.started) {
        answer_library_job(*job, stopping);
        signal_worker(*job, SIGTERM);
    }
    // Moved out first: answering can drop a client, which drops its jobs.
    for (const std::unique_ptr<LibraryJob>& job : std::exchange(library_.queue, {})) {
        answer_library_job(*job, stopping);
    }
    summarize_library_jobs();
}

void Supervisor::drop_library_jobs(std::uint64_t client) {
    std::erase_if(library_.queue, [client](const std::unique_ptr<LibraryJob>& job) {
        return job->client == client;
    });
    for (const std::unique_ptr<LibraryJob>& job : library_.started) {
        if (job->client == client && !job->answered) {
            job->answered = true;
            signal_worker(*job, SIGTERM);
        }
    }
}

std::size_t Supervisor::unanswered_library_jobs(std::optional<std::uint64_t> client) const {
    const auto counts = [client](const std::unique_ptr<LibraryJob>& job) {
        return !job->answered && (!client || job->client == *client);
    };
    return static_cast<std::size_t>(std::ranges::count_if(library_.queue, counts) +
                                    std::ranges::count_if(library_.started, counts));
}

void Supervisor::summarize_library_jobs() {
    if (library_.read + library_.analyzed + library_.refused + library_.unavailable == 0 ||
        unanswered_library_jobs() > 0) {
        return;
    }
    // Analyses are counted only when there were some
    // (specs/analysis-job/spec.md requirement 25).
    info(std::format("library jobs: {} read, {} refused, {} unavailable{}", library_.read,
                     library_.refused, library_.unavailable,
                     library_.analyzed > 0 ? std::format(", {} analyzed", library_.analyzed)
                                           : std::string{}));
    library_.read = 0;
    library_.analyzed = 0;
    library_.refused = 0;
    library_.unavailable = 0;
}

void Supervisor::drain_library_log(LibraryJob& job) {
    const std::string prefix = std::format("library job {}: ", job.number);
    const bool corrupt = drain_log_ring(
        job, prefix, [&](ipc::LogLevel level, std::uint64_t time, std::string_view text) {
            // Only what went wrong (requirement 14).
            if (level != ipc::LogLevel::Info && may_log(job)) {
                worker_line(level, time, text);
            }
        });
    if (corrupt && may_log(job)) {
        error(prefix + std::string{kCorruptWorkerLog});
    }
}

bool Supervisor::may_log(LibraryJob& job) {
    switch (library_.log_limit.ask(job.logged)) {
    case JobLogLimit::Answer::Log:
        return true;
    case JobLogLimit::Answer::LastWords:
        warning(std::format("{} library jobs have had lines in the logs; later ones have none",
                            kMaxLoggedLibraryJobs));
        break;
    case JobLogLimit::Answer::Drop:
        break;
    }
    return false;
}

std::uint64_t Supervisor::in_use() const {
    std::uint64_t used = 0;
    for (const std::unique_ptr<Load>& load : loads_) {
        used += load->reserved;
    }
    return used;
}

// ---- The UI (specs/ui-process/spec.md) ------------------------------------------------

int Supervisor::show_other_window(pid_t holder) {
    if (!options_->session_options.empty()) {
        std::string given;
        for (const std::string& option : options_->session_options) {
            given += (given.empty() ? "" : ", ") + option;
        }
        warning(std::format("kool_spin is running already (process {}): {} had no effect", holder,
                            given));
    }
    // NOLINTNEXTLINE(concurrency-mt-unsafe): there's no other thread yet
    const char* const token = std::getenv("XDG_ACTIVATION_TOKEN");
    if (const std::expected<void, std::string> shown =
            show_running_window(dir_, token == nullptr ? "" : token);
        !shown) {
        error(std::format("kool_spin is running already (process {}), but can't show its window: "
                          "{}",
                          holder, shown.error()));
        return kExitStartFailed;
    }
    // Not kExitOk, which start() returns for a session that has started.
    return kWindowShown;
}

void Supervisor::start_ui() {
    for (;;) {
        const std::expected<void, std::string> started = spawn_ui();
        if (started) {
            return;
        }
        error(started.error());
        refuse_shows(started.error());
        if (last_ui_end()) {
            return;
        }
    }
}

std::expected<void, std::string> Supervisor::spawn_ui() {
    if (std::expected<void, std::string> opened = open_ui_log(); !opened) {
        return opened;
    }
    std::filesystem::path program;
    if (options_->ui_program) {
        program = *options_->ui_program;
    } else if (std::expected<std::filesystem::path, std::error_code> found = default_ui_path()) {
        program = std::move(*found);
    } else {
        return std::unexpected{std::format("can't find ks-ui: {}", found.error().message())};
    }
    const std::vector<std::string> args{"--runtime-dir", dir_.string(), "--log-fd", "3"};
    const std::array<Inherit, 1> fds{Inherit{.parent = ui_.process.log_segment.get(), .child = 3}};
    const std::expected<pid_t, std::error_code> pid = spawn(program, args, fds);
    if (!pid) {
        return std::unexpected{
            std::format("can't start {}: {}", program.string(), pid.error().message())};
    }
    ui_.process.worker_pid = *pid;
    ui_.waited = {};
    ui_.killed = false;
    info(std::format("started ks-ui (process {})", *pid));
    return {};
}

std::expected<void, std::string> Supervisor::open_ui_log() {
    WorkerProcess& process = ui_.process;
    if (process.log_reader) {
        return {};
    }
    std::expected<ipc::Fd, std::error_code> segment =
        factory_->create(ipc::SegmentKind::Log, ipc::kLogLayoutVersion, ipc::kLogSegmentSize);
    if (!segment) {
        return std::unexpected{"can't create ks-ui's log segment: " + segment.error().message()};
    }
    std::expected<ipc::Region, ipc::MapFailure> region = ipc::Region::map(
        segment->get(), ipc::SegmentKind::Log, ipc::kLogLayoutVersion, ipc::Access::ReadWrite);
    auto* const ring = region ? region->at<ipc::LogSegment>(ipc::kSegmentHeaderSize) : nullptr;
    if (ring == nullptr) {
        return std::unexpected{std::string{"can't map ks-ui's log segment"}};
    }
    process.log_segment = std::move(*segment);
    process.log_region = std::make_unique<ipc::Region>(std::move(*region));
    process.log_reader = std::make_unique<ipc::LogReader>(*ring);
    if (session_.empty()) {
        return {};
    }
    const std::filesystem::path file = session_ / "ks-ui.log";
    std::expected<LogFile, std::error_code> log = LogFile::create(file, "ks-ui", clock_);
    if (!log) {
        warning(std::format("can't create {}: {}; ks-ui's lines go to standard error",
                            file.string(), log.error().message()));
        return {};
    }
    ui_.log = std::make_unique<LogFile>(std::move(*log));
    return {};
}

bool Supervisor::last_ui_end() {
    const Clock::time_point now = Clock::now();
    ui_.exits.push_back(now);
    std::erase_if(ui_.exits, [&](Clock::time_point at) { return now - at > crash_window(); });
    if (ui_.exits.size() < kLastUiExit) {
        return false;
    }
    error("ks-ui keeps failing; not restarting it (kool_spin --ui tries again)");
    if (!ui_.ever_attached && !any_deck_playing()) {
        // Nobody can see that it runs (requirement 8).
        forced_status_ = kExitStartFailed;
        begin_stop("it has no window, and nothing is playing");
    }
    return true;
}

void Supervisor::reap_ui() {
    const std::optional<int> status = reap(ui_.process);
    if (!status) {
        return;
    }
    ui_.process.worker_pid = 0;
    // Its last lines, before how it ended.
    drain_ui_log();
    const std::string how = std::format("ks-ui {}", how_it_ended(*status));
    if (stopping()) {
        info(how);
        return;
    }
    error(how);
    // Its connection closes by itself, but may be read after another attaches.
    ui_.client = 0;
    ui_.client_pid = 0;
    ui_.ping_id = 0;
    refuse_shows(how);
    if (!last_ui_end()) {
        start_ui();
    }
}

void Supervisor::watch_ui() {
    const Clock::duration passed = ui_.clock.pass(Clock::now());
    if (std::exchange(ui_.lost, false)) {
        refuse_shows("ks-ui closed its connection");
    }
    if (ui_.process.worker_pid <= 0 || ui_.killed || stopping()) {
        return;
    }
    ui_.waited += passed;
    const auto ms = [](Clock::duration d) {
        return std::chrono::duration_cast<std::chrono::milliseconds>(d).count();
    };
    Client* const client = ui_.client != 0 ? find_client(ui_.client) : nullptr;
    if (client == nullptr) {
        if (ui_.waited >= ui_start_timeout()) {
            kill_ui(std::format("ks-ui hasn't connected for {} ms", ms(ui_.waited)));
        }
    } else if (ui_.ping_id != 0) {
        if (ui_.waited >= ui_hang_timeout()) {
            kill_ui(std::format("ks-ui hasn't answered for {} ms", ms(ui_.waited)));
        }
    } else if (ui_.waited >= kUiPingInterval) {
        ui_.waited = {};
        ui_.ping_id = next_request();
        send_to_client(*client, ipc::Message{.request_id = ui_.ping_id, .body = ipc::msg::Ping{}});
    }
}

void Supervisor::kill_ui(std::string_view why) {
    error(std::format("{}; killing it", why));
    ui_.killed = true;
    signal_worker(ui_.process, SIGKILL);
}

void Supervisor::attach_ui(Client& client, std::uint32_t id) {
    if (stopping()) {
        send_to_client(client, error_message(id, ipc::ErrorCode::NotSupported, "stopping"));
        return;
    }
    const std::expected<pid_t, std::error_code> peer =
        ipc::peer_process_id(client.connection.socket());
    const pid_t pid = peer.value_or(0);
    const pid_t own = ui_.process.worker_pid;
    const bool another = own > 0 ? pid != own : ui_.client != 0 && ui_.client != client.id;
    if (another) {
        const std::string why =
            std::format("another UI is running (process {})", own > 0 ? own : ui_.client_pid);
        warning(std::format("refused client '{}' as the UI: {}", client.name, why));
        send_to_client(client, error_message(id, ipc::ErrorCode::Refused, why));
        return;
    }
    ui_.client = client.id;
    ui_.client_pid = pid;
    ui_.ever_attached = true;
    ui_.ping_id = 0;
    ui_.waited = {};
    info(std::format("client '{}' (process {}) is the UI", client.name, pid));
    send_to_client(client, ipc::Message{.request_id = id, .body = ipc::msg::UiAttached{}});
    // What an earlier connection was asked and didn't answer, too.
    ui_.lost = false;
    for (PendingShow& show : ui_.shows) {
        show.request = 0;
    }
    pass_shows();
}

void Supervisor::show_ui(Client& client, std::uint32_t id, std::string token) {
    if (stopping()) {
        send_to_client(client, error_message(id, ipc::ErrorCode::NotSupported, "stopping"));
        return;
    }
    info(std::format("client '{}' asked for the window", client.name));
    ui_.shows.push_back(PendingShow{
        .client = client.id, .client_request = id, .token = std::move(token), .request = 0});
    if (ui_.client != 0) {
        pass_shows();
    } else if (ui_.process.worker_pid <= 0) {
        ui_.exits.clear();
        start_ui();
    }
}

void Supervisor::pass_shows() {
    for (PendingShow& show : ui_.shows) {
        // Not a reference kept across the loop: sending may drop the client,
        // which clears the shows' owner but erases no client until the step
        // ends.
        Client* const client = ui_.client != 0 ? find_client(ui_.client) : nullptr;
        if (client == nullptr) {
            return;
        }
        if (show.request != 0) {
            continue;
        }
        show.request = next_request();
        send_to_client(*client, ipc::Message{.request_id = show.request,
                                             .body = ipc::msg::ShowUi{.token = show.token}});
    }
}

void Supervisor::refuse_shows(const std::string& why) {
    for (const PendingShow& show : std::exchange(ui_.shows, {})) {
        if (Client* const client = find_client(show.client)) {
            send_to_client(*client,
                           error_message(show.client_request, ipc::ErrorCode::Unavailable, why));
        }
    }
}

bool Supervisor::ui_answered(const Client& client, const ipc::Message& message) {
    if (client.id != ui_.client) {
        return false;
    }
    // An answer that comes too late, to what is no longer waited for, is fine.
    if (std::holds_alternative<ipc::msg::Pong>(message.body)) {
        if (message.request_id == ui_.ping_id) {
            ui_.ping_id = 0;
        }
        return true;
    }
    if (std::holds_alternative<ipc::msg::UiShown>(message.body)) {
        const auto found = std::ranges::find(ui_.shows, message.request_id, &PendingShow::request);
        if (found == ui_.shows.end()) {
            return true;
        }
        const PendingShow show = std::move(*found);
        ui_.shows.erase(found);
        if (Client* const asked = find_client(show.client)) {
            send_to_client(*asked, ipc::Message{.request_id = show.client_request,
                                                .body = ipc::msg::UiShown{}});
        }
        return true;
    }
    // Its answer to Stop: nothing waits for it but its end.
    return std::holds_alternative<ipc::msg::Done>(message.body) && stopping();
}

void Supervisor::tell_ui_to_stop() {
    ui_.stop_by = deadline_;
    refuse_shows("stopping");
    if (Client* const client = ui_.client != 0 ? find_client(ui_.client) : nullptr) {
        send_to_client(*client,
                       ipc::Message{.request_id = next_request(), .body = ipc::msg::Stop{}});
    } else {
        signal_worker(ui_.process, SIGTERM);
    }
}

void Supervisor::stop_ui() {
    // A UI outlives a supervisor that didn't stop its session (requirement 15).
    if (!ui_.stop_by) {
        return;
    }
    while (ui_.process.worker_pid > 0 && Clock::now() < *ui_.stop_by) {
        reap_ui();
        if (ui_.process.worker_pid > 0) {
            static_cast<void>(::poll(nullptr, 0, 10));
        }
    }
    if (ui_.process.worker_pid > 0) {
        warning("ks-ui didn't stop in time; killing it");
        static_cast<void>(kill_and_reap(ui_.process));
        ui_.process.worker_pid = 0;
        drain_ui_log();
    }
}

void Supervisor::drain_ui_log() {
    const auto write = [this](ipc::LogLevel level, std::uint64_t time, std::string_view text) {
        if (ui_.log && !ui_.log->error()) {
            static_cast<void>(ui_.log->write(time, level, text));
            const std::optional<std::error_code> failed = ui_.log->error();
            if (!failed) {
                return;
            }
            error(std::format("ks-ui.log failed: {}; ks-ui's lines go to standard error",
                              failed->message()));
        }
        *err_ << "ks-ui: " << ipc::format_log_line(clock_, time, level, text) << '\n' << std::flush;
    };
    if (drain_log_ring(ui_.process, {}, write)) {
        error("ks-ui's log ring is corrupt; it won't be read again");
    }
}

ipc::msg::DeckFiles Supervisor::deck_files() const {
    ipc::msg::DeckFiles files;
    for (const std::unique_ptr<Load>& load : loads_) {
        // The engine still holds a replaced track for a while: the newest is
        // the one on the deck.
        ipc::msg::DeckFile& file = std::span{files.decks}[load->deck];
        if ((load->engine == EngineHold::Waiting || load->engine == EngineHold::Holds) &&
            !load->unloaded && load->track_id > file.track_id) {
            file = ipc::msg::DeckFile{.track_id = load->track_id, .path = load->path};
        }
    }
    return files;
}

void Supervisor::watch_decks(Client& client, std::uint32_t id) {
    client.files = deck_files();
    send_to_client(client, ipc::Message{.request_id = id, .body = *client.files});
}

void Supervisor::tell_deck_files() {
    if (std::ranges::none_of(clients_, [](const Client& c) { return c.files.has_value(); })) {
        return;
    }
    const ipc::msg::DeckFiles files = deck_files();
    for (Client& client : clients_) {
        if (client.files && *client.files != files) {
            client.files = files;
            send_to_client(client, ipc::Message{.request_id = 0, .body = files});
        }
    }
}

/// The program `name` in the directory that holds this process's executable.
std::expected<std::filesystem::path, std::error_code> next_to_self(std::string_view name) {
    std::error_code error;
#ifdef __APPLE__
    std::uint32_t size = 0;
    static_cast<void>(::_NSGetExecutablePath(nullptr, &size));
    std::string path(size, '\0');
    if (::_NSGetExecutablePath(path.data(), &size) != 0) {
        return std::unexpected{std::make_error_code(std::errc::no_such_file_or_directory)};
    }
    path.resize(path.find('\0'));
    const std::filesystem::path self = std::filesystem::canonical(path, error);
#else
    const std::filesystem::path self = std::filesystem::read_symlink("/proc/self/exe", error);
#endif
    if (error) {
        return std::unexpected{error};
    }
    return self.parent_path() / name;
}

} // namespace

std::expected<std::filesystem::path, std::error_code> default_engine_path() {
    return next_to_self("ks-engine");
}

std::expected<std::filesystem::path, std::error_code> default_worker_path() {
    return next_to_self("ks-worker");
}

std::expected<std::filesystem::path, std::error_code> default_ui_path() {
    return next_to_self("ks-ui");
}

int run(const Options& options, std::ostream& out, std::ostream& err) {
    if (options.help) {
        out << usage();
        return kExitOk;
    }
    Supervisor supervisor{options, err};
    return supervisor.run();
}

} // namespace ks::supervisor
