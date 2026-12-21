// SPDX-License-Identifier: GPL-3.0-or-later
// ks_fake_analysis_worker: stands in for ks-worker in
// specs/analysis-job/spec.md's acceptance tests, as ks_fake_library_worker
// does in specs/library-jobs/spec.md's. Without --library, it becomes the real
// ks-worker. With it, it takes one ReadFile or one Analyze, and what it does
// comes from the file it's asked to read or analyze: a text file whose first
// line is "ks-fake-job", then one setting per line:
//
//   started <path>          once it has the job, creates this file, holding
//                           its process ID
//   wait <path>             then waits until this file exists
//   answered <path>         creates this file once it has sent its answer
//   linger <path>           after answering, waits until this file exists
//                           before it exits
//   end read <title>        answers a ReadFile with a FileRead whose title is
//                           <title>
//   end analyze <bpm>       answers an Analyze with an Analyzed of 10 s at
//                           44.1 kHz with a grid at <bpm>, and writes 4 beats
//                           and 1,000 waveform points into the segment
//   end analyze-backwards   the same, but with beats that go backwards
//   end bad-analysis        sends an Analyzed with a NaN BPM, then hangs
//   end refuse <text>       answers with Error Refused and <text>
//   end crash               answers the Ping, then kills itself with SIGSEGV
//   end hang                answers the Ping, and nothing more
//   ignore-sigterm          never takes its stop signals, and doesn't stop
//                           when its socket closes
//
// It answers the Pings that come before the job only once it has read the
// script. Like ks-worker, it blocks SIGTERM, SIGINT, and SIGHUP, checks for
// them at least every 10 ms, and exits with status 0 on a stop signal or when
// its socket closes, unless it ignores them. A file that isn't a script is
// refused. Whatever the script says, it exits as soon as the process that
// started it has gone.

#include <ks/analysis/versions.h>
#include <ks/ipc/analysis_segment.h>
#include <ks/ipc/child_process.h>
#include <ks/ipc/connection.h>
#include <ks/ipc/fd.h>
#include <ks/ipc/frame.h>
#include <ks/ipc/messages.h>
#include <ks/ipc/region.h>

#include <poll.h>
#include <sys/resource.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <expected>
#include <filesystem>
#include <fstream>
#include <limits>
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

/// How often it checks for a stop signal, and for the files it waits for.
constexpr milliseconds kTick{10};

/// The most of the file it reads.
constexpr std::size_t kMaxScriptSize = 65'536;

/// How it ends.
enum class End : std::uint8_t { Read, Analyze, AnalyzeBackwards, BadAnalysis, Refuse, Crash, Hang };

/// What the file asks for.
struct Script {
    fs::path started;
    fs::path wait;
    fs::path answered;
    fs::path linger;
    End end = End::Read;
    /// The title, the BPM, or the refusal's text.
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
        {"analyze", End::Analyze},
        {"analyze-backwards", End::AnalyzeBackwards},
        {"bad-analysis", End::BadAnalysis},
        {"refuse", End::Refuse},
        {"crash", End::Crash},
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
    if (!std::getline(lines, line) || line != "ks-fake-job") {
        return std::nullopt;
    }
    Script script;
    while (std::getline(lines, line)) {
        const auto [key, value] = split(line);
        if (key == "started") {
            script.started = value;
        } else if (key == "wait") {
            script.wait = value;
        } else if (key == "answered") {
            script.answered = value;
        } else if (key == "linger") {
            script.linger = value;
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
    if (path.empty()) {
        return;
    }
    fs::path temporary = path;
    temporary += ".tmp";
    {
        std::ofstream out{temporary, std::ios::binary};
        out << ::getpid() << '\n';
    }
    std::error_code ignored;
    fs::rename(temporary, path, ignored);
}

/// Kills this process with `signal`, by its default action. Leaves no core
/// file.
void die_by(int signal) {
    const rlimit none{.rlim_cur = 0, .rlim_max = 0};
    static_cast<void>(::setrlimit(RLIMIT_CORE, &none));
    static_cast<void>(std::signal(signal, SIG_DFL));
    static_cast<void>(::kill(::getpid(), signal));
    ::_exit(1);
}

/// The job, with its descriptors, and the Pings that came before it.
struct Job {
    std::uint32_t id = 0;
    bool analyze = false;
    ipc::Fd file;
    ipc::Fd segment;
    std::vector<std::uint32_t> pings;
};

/// The summary of the fake analysis: 10 s at 44.1 kHz, a grid at `bpm`, 4
/// beats, and 1,000 points.
msg::Analysis fake_analysis(double bpm) {
    return msg::Analysis{.hash_low = 1,
                         .hash_high = 2,
                         .hash_version = 2,
                         .beats_version = ks::analysis::kBeatsVersion,
                         .loudness_version = ks::analysis::kLoudnessVersion,
                         .waveform_version = ks::analysis::kWaveformVersion,
                         .sample_rate = 44'100,
                         .frames = 441'000,
                         .has_grid = true,
                         .bpm = bpm,
                         .first_beat = 0.0,
                         .beats = 4,
                         .has_integrated = true,
                         .integrated = -10.0,
                         .range = 3.0,
                         .has_true_peak = true,
                         .true_peak = -1.0,
                         .frames_per_point = 441,
                         .points = 1'000};
}

class FakeAnalysisWorker {
public:
    explicit FakeAnalysisWorker(ipc::Connection supervisor)
        : supervisor_{std::move(supervisor)}, parent_{::getppid()} {}

    int run() {
        std::optional<Job> job = next_job();
        if (!job) {
            return 0;
        }
        const std::optional<Script> script = parse(read_file(job->file.get()));
        if (script) {
            script_ = *script;
        }
        write_marker(script_.started);
        for (const std::uint32_t ping : job->pings) {
            send(ipc::Message{.request_id = ping, .body = msg::Pong{}});
        }
        flush();
        if (!script) {
            error(job->id, "not a script");
            return 0;
        }
        if (!wait_for(script_.wait)) {
            return 0;
        }
        return end(*job);
    }

private:
    /// Ends as the script says.
    int end(const Job& job) {
        switch (script_.end) {
        case End::Read:
            send(ipc::Message{.request_id = job.id, .body = read_result()});
            return answered();
        case End::Analyze:
        case End::AnalyzeBackwards:
            if (!write_segment(job.segment.get(), script_.end == End::AnalyzeBackwards)) {
                error(job.id, "can't map the segment");
                return 0;
            }
            send(ipc::Message{.request_id = job.id,
                              .body = msg::Analyzed{.analysis = fake_analysis(bpm())}});
            return answered();
        case End::BadAnalysis:
            send_bad_analysis(job.id);
            break;
        case End::Refuse:
            error(job.id, script_.text);
            return 0;
        case End::Crash:
            die_by(SIGSEGV);
            return 1;
        case End::Hang:
            break;
        }
        while (next_tick()) {
        }
        return 0;
    }

    /// Flushes the answer, says so, and lingers if asked.
    int answered() {
        flush();
        write_marker(script_.answered);
        static_cast<void>(wait_for(script_.linger));
        return 0;
    }

    /// The BPM the script names, or 120.
    [[nodiscard]] double bpm() const {
        const char* const begin = script_.text.c_str();
        // NOLINTNEXTLINE(misc-const-correctness): strtod() takes a char**
        char* end = nullptr;
        const double value = std::strtod(begin, &end);
        return end != begin && value >= 10.0 && value <= 1'000.0 ? value : 120.0;
    }

    [[nodiscard]] msg::FileRead read_result() const {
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

    /// Writes the fake beats, forwards or backwards, and points into the
    /// segment `fd`. False if it can't be mapped.
    static bool write_segment(int fd, bool backwards) {
        std::expected<ipc::Region, ipc::MapFailure> region = ipc::Region::map(
            fd, ipc::SegmentKind::Analysis, ipc::kAnalysisLayoutVersion, ipc::Access::ReadWrite);
        if (!region || region->bytes().size() < ipc::kAnalysisSegmentSize) {
            return false;
        }
        std::array<std::uint64_t, 4> beats{0, 22'050, 44'100, 66'150};
        if (backwards) {
            std::ranges::reverse(beats);
        }
        const std::span<std::byte> bytes = region->bytes();
        std::memcpy(bytes.subspan(ipc::kAnalysisBeatsOffset).data(), beats.data(), sizeof beats);
        std::vector<ipc::WaveformPoint> points(1'000);
        std::uint8_t value = 0;
        for (ipc::WaveformPoint& point : points) {
            point = ipc::WaveformPoint{.low = value, .mid = value, .high = value};
            ++value;
        }
        std::memcpy(bytes.subspan(ipc::kAnalysisWaveformOffset).data(), points.data(),
                    points.size() * sizeof(ipc::WaveformPoint));
        return true;
    }

    /// Sends an Analyzed whose BPM is NaN, which encode() would refuse.
    void send_bad_analysis(std::uint32_t id) {
        std::expected<ipc::Frame, ipc::MessageError> frame = ipc::encode(ipc::Message{
            .request_id = id, .body = msg::Analyzed{.analysis = fake_analysis(120.0)}});
        // The BPM follows the hash's halves and version, the three analyzers'
        // versions, the rate, the frames, and the grid's flag.
        constexpr std::size_t kBpmAt = 8 + 8 + 4 + 4 + 4 + 4 + 4 + 8 + 1;
        if (frame && frame->body.size() >= kBpmAt + 8) {
            const auto nan =
                std::bit_cast<std::array<std::byte, 8>>(std::numeric_limits<double>::quiet_NaN());
            std::ranges::copy(nan, frame->body.begin() + static_cast<std::ptrdiff_t>(kBpmAt));
            if (!supervisor_.send(*frame, {})) {
                open_ = false;
            }
            flush();
        }
    }

    /// Waits for `path` to exist, if it names a file. False if it should exit
    /// instead.
    [[nodiscard]] bool wait_for(const fs::path& path) {
        std::error_code ignored;
        while (!path.empty() && !fs::exists(path, ignored)) {
            if (!next_tick()) {
                return false;
            }
        }
        return true;
    }

    /// Waits a tick, reading and dropping what the supervisor sends. False if
    /// it should exit.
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

    /// Waits for the job, keeping the Pings that come before it.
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
            } else if (std::holds_alternative<msg::Analyze>(message->body) &&
                       frame->fds.size() == 2) {
                job.id = message->request_id;
                job.analyze = true;
                job.file = std::move(frame->fds.front());
                job.segment = std::move(frame->fds.back());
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
        if (frame && !supervisor_.send(*frame, {})) {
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

int fake_analysis_worker(std::span<char*> args) {
    if (ipc::block_stop_signals()) {
        return 1;
    }
    const int supervisor_fd = fd_option(args, "--supervisor-fd");
    if (!ipc::adopt_socket(supervisor_fd)) {
        return 1;
    }
    // Its log segment, kept open and unused.
    const int log_fd = fd_option(args, "--log-fd");
    const ipc::Fd log{log_fd >= 0 && ipc::adopt_descriptor(log_fd) ? log_fd : -1};
    FakeAnalysisWorker worker{ipc::Connection{ipc::Fd{supervisor_fd}}};
    return worker.run();
}

} // namespace

int main(int argc, char** argv) {
    const std::span<char*> args{argv, static_cast<std::size_t>(argc)};
    const bool library = std::ranges::any_of(
        args, [](const char* arg) { return std::string_view{arg} == "--library"; });
    if (!library) {
        ::execv(KS_WORKER_PATH, argv);
        return 1;
    }
    try {
        return fake_analysis_worker(args);
    } catch (...) {
        return 2;
    }
}
