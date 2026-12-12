// SPDX-License-Identifier: GPL-3.0-or-later
// ks_fake_library_worker: stands in for ks-worker in
// specs/library-jobs/spec.md's acceptance tests. Without --library, it becomes
// the real ks-worker, so a test can load and play real tracks beside fake
// library jobs. With it, what it does comes from the file it's asked to read:
// a text file whose first line is "ks-fake-read", then one setting per line:
//
//   started <path>     once it has the job, creates this file, holding its
//                      process ID
//   wait <path>        then waits until this file exists
//   end read <title>   answers with a FileRead whose title is <title>
//   end refuse <text>  answers with Error Refused and <text>
//   end crash          answers the Ping, then kills itself with SIGSEGV
//   end crash-early    kills itself with SIGKILL before it answers the Ping
//   end bad-frame      sends a frame header with version 0, then hangs
//   end bad-read       sends a FileRead with a rate of 0, then hangs
//   end hang           answers the Ping, and nothing more
//   ignore-sigterm     never takes its stop signals, and doesn't stop when
//                      its socket closes, so only SIGKILL stops it while its
//                      supervisor runs
//
// Because the script comes with the ReadFile, it answers the Ping that comes
// before it only once it has read the script. Like ks-worker, it blocks
// SIGTERM, SIGINT, and SIGHUP, checks for them at least every 10 ms, and
// exits with status 0 on a stop signal or when its socket closes, unless it
// ignores them. A file that isn't a script is refused.
//
// Whatever the script says, it exits as soon as it finds that the process
// that started it has gone, so a test that dies, and takes kool_spin with it,
// leaves no fake worker behind.

#include <ks/ipc/child_process.h>
#include <ks/ipc/connection.h>
#include <ks/ipc/fd.h>
#include <ks/ipc/frame.h>
#include <ks/ipc/messages.h>

#include <poll.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <variant>
#include <vector>

namespace {

namespace fs = std::filesystem;
namespace ipc = ks::ipc;
namespace msg = ks::ipc::msg;
using std::chrono::milliseconds;

/// How often it checks for a stop signal, and for the file it waits for.
constexpr milliseconds kTick{10};

/// The most of the file it reads.
constexpr std::size_t kMaxScriptSize = 65'536;

/// How it ends.
enum class End : std::uint8_t { Read, Refuse, Crash, CrashEarly, BadFrame, BadRead, Hang };

/// What the file asks for.
struct Script {
    fs::path started;
    fs::path wait;
    End end = End::Read;
    /// The title, or the refusal's text.
    std::string text;
    bool ignore_sigterm = false;
};

/// `line` split at its first space.
std::pair<std::string_view, std::string_view> split(std::string_view line) {
    const std::size_t space = line.find(' ');
    if (space == std::string_view::npos) {
        return {line, {}};
    }
    return {line.substr(0, space), line.substr(space + 1)};
}

/// The end that `word` names, or nothing.
std::optional<End> end_of(std::string_view word) {
    constexpr std::array<std::pair<std::string_view, End>, 7> kEnds{{
        {"read", End::Read},
        {"refuse", End::Refuse},
        {"crash", End::Crash},
        {"crash-early", End::CrashEarly},
        {"bad-frame", End::BadFrame},
        {"bad-read", End::BadRead},
        {"hang", End::Hang},
    }};
    for (const auto& [name, end] : kEnds) {
        if (name == word) {
            return end;
        }
    }
    return std::nullopt;
}

/// The script in `text`, or nothing if it isn't one.
std::optional<Script> parse(const std::string& text) {
    std::istringstream lines{text};
    std::string line;
    if (!std::getline(lines, line) || line != "ks-fake-read") {
        return std::nullopt;
    }
    Script script;
    while (std::getline(lines, line)) {
        const auto [key, value] = split(line);
        if (key == "started") {
            script.started = value;
        } else if (key == "wait") {
            script.wait = value;
        } else if (key == "ignore-sigterm") {
            script.ignore_sigterm = true;
        } else if (key == "end") {
            const auto [word, rest] = split(value);
            const std::optional<End> end = end_of(word);
            if (!end) {
                return std::nullopt;
            }
            script.end = *end;
            script.text = rest;
        } else {
            return std::nullopt;
        }
    }
    return script;
}

/// Up to kMaxScriptSize bytes of the file open as `fd`, from its start.
std::string read_file(int fd) {
    std::string text;
    std::array<char, 4'096> buffer{};
    while (text.size() < kMaxScriptSize) {
        const ssize_t got =
            ::pread(fd, buffer.data(), buffer.size(), static_cast<off_t>(text.size()));
        if (got == -1 && errno == EINTR) {
            continue;
        }
        if (got <= 0) {
            break;
        }
        text.append(buffer.data(), static_cast<std::size_t>(got));
    }
    return text;
}

/// Creates `path`, holding this process's ID, by renaming, so that no one
/// reads half of it.
void write_marker(const fs::path& path) {
    fs::path temporary = path;
    temporary += ".tmp";
    {
        std::ofstream out{temporary, std::ios::binary};
        out << ::getpid() << '\n';
    }
    std::error_code ignored;
    fs::rename(temporary, path, ignored);
}

/// Kills this process with `signal`, by its default action: a sanitizer's
/// handler would exit with a status instead. Leaves no core file.
void die_by(int signal) {
    const rlimit none{.rlim_cur = 0, .rlim_max = 0};
    static_cast<void>(::setrlimit(RLIMIT_CORE, &none));
    static_cast<void>(std::signal(signal, SIG_DFL));
    static_cast<void>(::kill(::getpid(), signal));
    // A signal sent to itself is delivered before kill() returns.
    ::_exit(1);
}

/// The ReadFile, with its file, and the Pings that came before it.
struct Job {
    std::uint32_t id = 0;
    ipc::Fd file;
    std::vector<std::uint32_t> pings;
};

class FakeLibraryWorker {
public:
    explicit FakeLibraryWorker(ipc::Connection supervisor)
        : supervisor_{std::move(supervisor)}, parent_{::getppid()} {}

    int run() {
        const std::optional<Job> job = next_job();
        if (!job) {
            return 0;
        }
        const std::optional<Script> script = parse(read_file(job->file.get()));
        if (script) {
            script_ = *script;
        }
        if (!script_.started.empty()) {
            write_marker(script_.started);
        }
        if (script_.end == End::CrashEarly) {
            if (wait_to_go_on()) {
                die_by(SIGKILL);
            }
            return 0;
        }
        for (const std::uint32_t ping : job->pings) {
            send(ipc::Message{.request_id = ping, .body = msg::Pong{}});
        }
        flush();
        if (!script) {
            error(job->id, "not a script");
            return 0;
        }
        if (!wait_to_go_on()) {
            return 0;
        }
        return end(job->id);
    }

private:
    /// Ends as the script says.
    int end(std::uint32_t id) {
        switch (script_.end) {
        case End::Read:
            send(ipc::Message{.request_id = id, .body = result()});
            flush();
            return 0;
        case End::Refuse:
            error(id, script_.text);
            return 0;
        case End::Crash:
        case End::CrashEarly:
            die_by(SIGSEGV);
            return 1;
        case End::BadFrame:
            send_bad_frame();
            break;
        case End::BadRead:
            send_bad_read(id);
            break;
        case End::Hang:
            break;
        }
        // Until a stop signal, or the socket closing, unless it ignores them.
        while (next_tick()) {
        }
        return 0;
    }

    /// The FileRead it answers with.
    [[nodiscard]] msg::FileRead result() const {
        msg::FileRead read{.hash_low = 1,
                           .hash_high = 2,
                           .hash_version = 1,
                           .sample_rate = 44'100,
                           .channels = 2,
                           .frames = 1'000,
                           .codec = "fake",
                           .tags = {}};
        read.tags.front() = script_.text;
        return read;
    }

    /// Sends a frame header with version 0, which every connection refuses.
    void send_bad_frame() const {
        std::expected<std::vector<std::byte>, ipc::FrameError> frame = ipc::encode_frame(
            static_cast<std::uint16_t>(ipc::MessageType::Pong), 1, std::span<const std::byte>{}, 0);
        if (frame) {
            std::ranges::fill(std::span{*frame}.first(2), std::byte{0});
            static_cast<void>(::send(supervisor_.socket(), frame->data(), frame->size(), 0));
        }
    }

    /// Sends a FileRead with a rate of 0, which encode() would refuse.
    void send_bad_read(std::uint32_t id) {
        std::expected<ipc::Frame, ipc::MessageError> frame =
            ipc::encode(ipc::Message{.request_id = id, .body = result()});
        // The rate follows the hash's halves and its version.
        constexpr std::size_t kRateAt = 8 + 8 + 4;
        if (frame && frame->body.size() >= kRateAt + 4) {
            std::ranges::fill(std::span{frame->body}.subspan(kRateAt, 4), std::byte{0});
            queue(*frame);
            flush();
        }
    }

    /// Waits for the script's file to exist. False if it should exit instead.
    [[nodiscard]] bool wait_to_go_on() {
        std::error_code ignored;
        while (!script_.wait.empty() && !fs::exists(script_.wait, ignored)) {
            if (!next_tick()) {
                return false;
            }
        }
        return true;
    }

    /// Waits a tick, reading and dropping what the supervisor sends. False if
    /// it should exit: its supervisor has gone, or, unless it ignores them, a
    /// stop signal came or the socket closed.
    [[nodiscard]] bool next_tick() {
        if (::getppid() != parent_) {
            return false;
        }
        if (!script_.ignore_sigterm && (ipc::take_stop_signal() || !open_)) {
            return false;
        }
        if (!open_) {
            std::this_thread::sleep_for(kTick);
            return true;
        }
        pollfd polled{.fd = supervisor_.socket(), .events = POLLIN, .revents = 0};
        static_cast<void>(::poll(&polled, 1, static_cast<int>(kTick.count())));
        open_ = supervisor_.receive().has_value();
        return true;
    }

    /// Waits for the ReadFile, keeping the Pings that come before it. Nothing
    /// if a stop signal came, or the socket closed.
    std::optional<Job> next_job() {
        Job job;
        for (;;) {
            if (ipc::take_stop_signal() || ::getppid() != parent_) {
                return std::nullopt;
            }
            pollfd polled{.fd = supervisor_.socket(), .events = POLLIN, .revents = 0};
            static_cast<void>(::poll(&polled, 1, static_cast<int>(kTick.count())));
            std::expected<std::optional<ipc::ReceivedFrame>, ipc::ConnectionFailure> received =
                supervisor_.receive();
            if (!received) {
                return std::nullopt;
            }
            std::optional<ipc::ReceivedFrame>& frame = *received;
            if (!frame) {
                continue;
            }
            const std::expected<ipc::Message, ipc::MessageError> message =
                ipc::decode(frame->frame);
            if (!message) {
                return std::nullopt;
            }
            if (std::holds_alternative<msg::Ping>(message->body)) {
                job.pings.push_back(message->request_id);
            } else if (std::holds_alternative<msg::ReadFile>(message->body) &&
                       frame->fds.size() == 1) {
                job.id = message->request_id;
                job.file = std::move(frame->fds.front());
                return job;
            }
        }
    }

    void error(std::uint32_t id, const std::string& text) {
        send(ipc::Message{.request_id = id,
                          .body = msg::Error{.code = ipc::ErrorCode::Refused, .text = text}});
        flush();
    }

    void send(const ipc::Message& message) {
        const std::expected<ipc::Frame, ipc::MessageError> frame = ipc::encode(message);
        if (frame) {
            queue(*frame);
        }
    }

    void queue(const ipc::Frame& frame) {
        if (!supervisor_.send(frame, {})) {
            open_ = false;
        }
    }

    /// Writes what's queued, for up to a second.
    void flush() {
        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds{1};
        while (supervisor_.flush() && supervisor_.has_queued() &&
               std::chrono::steady_clock::now() < until) {
            pollfd polled{.fd = supervisor_.socket(), .events = POLLOUT, .revents = 0};
            static_cast<void>(::poll(&polled, 1, static_cast<int>(kTick.count())));
        }
    }

    ipc::Connection supervisor_;
    pid_t parent_;
    bool open_ = true;
    Script script_;
};

/// The value after `name` in `args`, as a descriptor number, or -1.
int fd_option(std::span<char*> args, std::string_view name) {
    for (std::size_t i = 1; i + 1 < args.size(); ++i) {
        if (std::string_view{args[i]} == name) {
            const std::string_view text{args[i + 1]};
            int value = -1;
            const auto [end, parsed] =
                std::from_chars(std::to_address(text.begin()), std::to_address(text.end()), value);
            return parsed == std::errc{} ? value : -1;
        }
    }
    return -1;
}

int fake_library_worker(std::span<char*> args) {
    if (ipc::block_stop_signals()) {
        return 1;
    }
    const int supervisor_fd = fd_option(args, "--supervisor-fd");
    if (!ipc::adopt_socket(supervisor_fd)) {
        return 1;
    }
    // Its log segment, kept open and unused: the supervisor reads an empty
    // ring.
    const int log_fd = fd_option(args, "--log-fd");
    const ipc::Fd log{log_fd >= 0 && ipc::adopt_descriptor(log_fd) ? log_fd : -1};
    FakeLibraryWorker worker{ipc::Connection{ipc::Fd{supervisor_fd}}};
    return worker.run();
}

} // namespace

int main(int argc, char** argv) {
    const std::span<char*> args{argv, static_cast<std::size_t>(argc)};
    const bool library = std::ranges::any_of(
        args, [](const char* arg) { return std::string_view{arg} == "--library"; });
    if (!library) {
        // The real worker, with the same arguments and descriptors.
        ::execv(KS_WORKER_PATH, argv);
        return 1;
    }
    try {
        return fake_library_worker(args);
    } catch (...) {
        return 2;
    }
}
