// SPDX-License-Identifier: GPL-3.0-or-later
// Acceptance tests for specs/read-job/spec.md: ks-worker's read job, with the
// test as its supervisor (requirements 14 to 19).

#include <ks/decode/decoder.h>
#include <ks/decode/identity.h>
#include <ks/ipc/connection.h>
#include <ks/ipc/fd.h>
#include <ks/ipc/fd_passing.h>
#include <ks/ipc/frame.h>
#include <ks/ipc/log.h>
#include <ks/ipc/messages.h>
#include <ks/ipc/region.h>
#include <ks/ipc/track_segment.h>
#include <ks/supervisor/spawn.h>
#include <ks/tags/tags.h>

#include "decode_support.h"
#include "processes_support.h"
#include "read_support.h"
#include <catch2/catch_test_macros.hpp>
#include <sys/resource.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <concepts>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <variant>
#include <vector>

namespace {

using ks::decode::test::make_segment;
using ks::decode::test::open_file;
using ks::decode::test::Segment;
using ks::decode::test::source_for;
using ks::decode::test::write_long_wav;
using ks::ipc::Connection;
using ks::ipc::ErrorCode;
using ks::ipc::Fd;
using ks::ipc::Frame;
using ks::ipc::LogLevel;
using ks::ipc::LogReader;
using ks::ipc::LogRecord;
using ks::ipc::LogSegment;
using ks::ipc::Message;
using ks::ipc::SegmentKind;
using ks::ipc::socket_pair;
using ks::ipc::test::set_nonblocking;
using ks::ipc::test::TempDir;
using ks::processes::test::error_code;
using ks::processes::test::is;
using ks::processes::test::Process;
using ks::processes::test::receive;
using ks::processes::test::Received;
using ks::processes::test::send;
using ks::read_job::test::copy_fixture;
using ks::read_job::test::distinct_tags;
using ks::read_job::test::fixture;
using ks::read_job::test::kTagFields;
using ks::read_job::test::never;
using ks::read_job::test::tag_file;
using ks::supervisor::Inherit;
namespace msg = ks::ipc::msg;
using Clock = std::chrono::steady_clock;
using std::chrono::milliseconds;

/// The program under test.
constexpr std::string_view kWorkerPath = KS_WORKER_PATH;

/// True when the test is built with AddressSanitizer or ThreadSanitizer,
/// which slow a process down.
constexpr bool kSlowSanitizer =
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
    true;
#elifdef __has_feature
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
    true;
#else
    false;
#endif
#else
    false;
#endif

/// How long a stopped worker may take to exit, as in the decode worker's
/// "Worker: stopping": 100 ms, or 300 ms under AddressSanitizer or
/// ThreadSanitizer.
constexpr milliseconds kStopTime{kSlowSanitizer ? 300 : 100};

/// How many workers a stopping test stops, at most, for one to exit within
/// kStopTime.
constexpr std::size_t kStopTries = 5;

/// A worker started as the supervisor would start it, through a shell that
/// sends its standard error to a file: spawn() can't redirect it.
struct Worker {
    TempDir dir;
    std::filesystem::path stderr_path;
    /// The supervisor's end of the socket pair, non-blocking.
    std::unique_ptr<Connection> socket;
    /// The log segment, mapped read-write.
    std::unique_ptr<Segment> log;
    Process process;
};

/// The shell command that runs "$@" with standard error appended to "$0".
constexpr std::string_view kWithStderr = R"(exec "$@" 2>>"$0")";

/// Starts `kWorkerPath` with `args`, inheriting `fds`, through the shell,
/// with standard error going to `stderr_path`.
Process start_with_stderr(const std::filesystem::path& stderr_path,
                          const std::vector<std::string>& args,
                          const std::vector<Inherit>& fds = {}) {
    std::vector<std::string> shell_args{"-c", std::string{kWithStderr}, stderr_path.string(),
                                        std::string{kWorkerPath}};
    shell_args.insert(shell_args.end(), args.begin(), args.end());
    return ks::processes::test::start("/bin/sh", shell_args, fds);
}

/// Starts a worker with its socket at 3 and a log segment at 4, and
/// `--library` if `library`.
std::unique_ptr<Worker> start_worker(bool library = true) {
    auto worker = std::make_unique<Worker>();
    REQUIRE(!worker->dir.path().empty());
    worker->stderr_path = worker->dir.path() / "stderr.txt";
    std::expected<std::pair<Fd, Fd>, std::error_code> pair = socket_pair();
    REQUIRE(pair.has_value());
    worker->log =
        make_segment(SegmentKind::Log, ks::ipc::kLogLayoutVersion, ks::ipc::kLogSegmentSize);
    const std::vector<Inherit> fds{{.parent = pair->second.get(), .child = 3},
                                   {.parent = worker->log->fd.get(), .child = 4}};
    std::vector<std::string> args{"--supervisor-fd", "3", "--log-fd", "4"};
    if (library) {
        args.emplace_back("--library");
    }
    worker->process = start_with_stderr(worker->stderr_path, args, fds);
    REQUIRE(worker->process.pid() > 0);
    // Only the worker holds its end now, so the test sees it close.
    pair->second.reset();
    REQUIRE(set_nonblocking(pair->first.get()));
    worker->socket = std::make_unique<Connection>(std::move(pair->first));
    return worker;
}

/// What the worker wrote to standard error.
std::string stderr_of(const Worker& worker) {
    std::ifstream file{worker.stderr_path};
    return {std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{}};
}

/// Sends a ReadFile for the file at `path`, with request ID `id`. The reply
/// isn't read.
void send_read(Worker& worker, const std::filesystem::path& path, std::uint32_t id) {
    const Fd file = open_file(path);
    REQUIRE(file.get() >= 0);
    const std::vector<int> fds{file.get()};
    REQUIRE(send(*worker.socket, Message{.request_id = id, .body = msg::ReadFile{}}, fds));
}

/// Sends a ReadFile for the file at `path`, and returns the reply.
std::optional<Received> read_file(Worker& worker, const std::filesystem::path& path,
                                  std::uint32_t id) {
    send_read(worker, path, id);
    return receive(*worker.socket);
}

/// Sends a Probe for the file at `path`, and returns the reply.
std::optional<Received> probe(Worker& worker, const std::filesystem::path& path, std::uint32_t id) {
    const Fd file = open_file(path);
    REQUIRE(file.get() >= 0);
    const std::vector<int> fds{file.get()};
    REQUIRE(send(*worker.socket, Message{.request_id = id, .body = msg::Probe{}}, fds));
    return receive(*worker.socket);
}

/// The FileRead in `received`, or nothing if it isn't one.
std::optional<msg::FileRead> file_read_of(const std::optional<Received>& received) {
    if (!received) {
        return std::nullopt;
    }
    const auto* const read = std::get_if<msg::FileRead>(&received->message.body);
    if (read == nullptr) {
        return std::nullopt;
    }
    return *read;
}

/// The Error's text in `received`, or nothing if it isn't an Error.
std::optional<std::string> error_text(const std::optional<Received>& received) {
    if (!received) {
        return std::nullopt;
    }
    const auto* const error = std::get_if<msg::Error>(&received->message.body);
    if (error == nullptr) {
        return std::nullopt;
    }
    return error->text;
}

/// True if a Ping with request ID `id` is answered with a Pong with that ID.
bool pings(Worker& worker, std::uint32_t id) {
    return send(*worker.socket, Message{.request_id = id, .body = msg::Ping{}}) &&
           is<msg::Pong>(receive(*worker.socket), id);
}

/// The lines in the worker's log segment.
std::vector<LogRecord> records_of(const Worker& worker) {
    auto* const segment = worker.log->region->at<LogSegment>(ks::ipc::kSegmentHeaderSize);
    REQUIRE(segment != nullptr);
    LogReader reader{*segment};
    std::vector<LogRecord> records;
    while (const std::optional<LogRecord> record = reader.next()) {
        records.push_back(*record);
    }
    return records;
}

/// A record's text, with its length clamped to the record.
std::string text_of(const LogRecord& record) {
    const std::size_t length = std::min<std::uint64_t>(record.length, ks::ipc::kLogTextSize);
    const std::span<const std::uint8_t> bytes = std::span{record.text}.first(length);
    return std::string{bytes.begin(), bytes.end()};
}

/// True if a record in `records` is at `level` and contains `phrase`.
bool has_line(const std::vector<LogRecord>& records, LogLevel level, std::string_view phrase) {
    return std::ranges::any_of(records, [&](const LogRecord& record) {
        return record.level == static_cast<std::uint64_t>(level) &&
               text_of(record).find(phrase) != std::string::npos;
    });
}

/// The lines in `records`, for CAPTURE.
std::vector<std::string> texts_of(const std::vector<LogRecord>& records) {
    std::vector<std::string> texts;
    texts.reserve(records.size());
    for (const LogRecord& record : records) {
        texts.push_back(text_of(record));
    }
    return texts;
}

/// The nice value of process `pid`, or nothing if it can't be read.
std::optional<int> nice_of(pid_t pid) {
    // getpriority() can return -1 as a value: errno tells.
    errno = 0;
    const int nice = ::getpriority(PRIO_PROCESS, static_cast<id_t>(pid));
    if (nice == -1 && errno != 0) {
        return std::nullopt;
    }
    return nice;
}

/// How long `process` takes to exit after `since`. It must exit within ten
/// times kStopTime.
milliseconds exit_time(Process& process, Clock::time_point since) {
    const std::optional<int> status = process.wait(kStopTime * 10);
    REQUIRE(status.has_value());
    CHECK(status == 0);
    return std::chrono::duration_cast<milliseconds>(Clock::now() - since);
}

/// Calls `stop`, which starts a worker, stops it, checks how it ended, and
/// returns how long it took to exit, until a worker exits within kStopTime
/// or kStopTries have been stopped. Returns each worker's exit time.
template <std::invocable Stop>
std::vector<milliseconds::rep> stop_times(Stop stop) {
    std::vector<milliseconds::rep> times;
    while (times.size() < kStopTries && (times.empty() || milliseconds{times.back()} > kStopTime)) {
        const milliseconds took = stop();
        times.push_back(took.count());
    }
    return times;
}

/// True if the socket has nothing to read yet, and is still open.
bool nothing_sent(Worker& worker) {
    const std::expected<std::optional<ks::ipc::ReceivedFrame>, ks::ipc::ConnectionFailure> frame =
        worker.socket->receive();
    return frame.has_value() && !frame->has_value();
}

/// How a stopped worker's socket ended.
enum class AfterStop : std::uint8_t {
    /// It closed, or failed, with no frame on it first: the worker stopped
    /// without replying.
    NoReply,
    /// Its FileRead came: it had finished hashing before it was paused, and
    /// read the tags, which nothing stops, so the stop came too late to test.
    FinishedFirst,
    /// Another frame came, or the socket stayed open for 5 s.
    Wrong,
};

/// How the socket of a worker stopped while reading request `id` ends.
AfterStop after_stop(Worker& worker, std::uint32_t id) {
    const Clock::time_point deadline = Clock::now() + milliseconds{5'000};
    while (Clock::now() < deadline) {
        const std::expected<std::optional<ks::ipc::ReceivedFrame>, ks::ipc::ConnectionFailure>
            received = worker.socket->receive();
        if (!received) {
            return AfterStop::NoReply;
        }
        if (received->has_value()) {
            const std::expected<Message, ks::ipc::MessageError> message =
                ks::ipc::decode((*received)->frame);
            return message && message->request_id == id &&
                           std::holds_alternative<msg::FileRead>(message->body)
                       ? AfterStop::FinishedFirst
                       : AfterStop::Wrong;
        }
        static_cast<void>(ks::ipc::test::wait_readable(worker.socket->socket(), 100));
    }
    return AfterStop::Wrong;
}

/// The request ID of pause_while_reading()'s ReadFile.
constexpr std::uint32_t kPausedRead = 2;

/// Starts a library worker reading the long WAV at `path`, and pauses it
/// with SIGSTOP partway: after a moment's reading, before it has replied.
/// If it replied first, starts again with half the wait, down to 250 us, up
/// to 20 times, and fails the test if every try finished first. The worker
/// reads with pread(), so nothing outside it shows how far it has got; and
/// on a busy macOS runner, a 5 ms sleep can last as long as the whole read.
std::unique_ptr<Worker> pause_while_reading(const std::filesystem::path& path) {
    constexpr int kTries = 20;
    constexpr std::chrono::microseconds kShortestWait{250};
    std::chrono::microseconds wait{5'000};
    for (int attempt = 0; attempt < kTries; ++attempt) {
        std::unique_ptr<Worker> worker = start_worker();
        REQUIRE(pings(*worker, 1));
        send_read(*worker, path, kPausedRead);
        // Let it read for a moment: reading the 10-minute WAV takes longer.
        std::this_thread::sleep_for(wait);
        wait = std::max(wait / 2, kShortestWait);
        const pid_t pid = worker->process.pid();
        REQUIRE(::kill(pid, SIGSTOP) == 0);
        siginfo_t info{};
        int result = ::waitid(P_PID, static_cast<id_t>(pid), &info, WSTOPPED | WEXITED | WNOWAIT);
        while (result == -1 && errno == EINTR) {
            result = ::waitid(P_PID, static_cast<id_t>(pid), &info, WSTOPPED | WEXITED | WNOWAIT);
        }
        REQUIRE(result == 0);
        if (info.si_code != CLD_STOPPED) {
            continue;
        }
        if (nothing_sent(*worker)) {
            return worker;
        }
        ::kill(pid, SIGCONT);
    }
    FAIL("the worker read the whole file before it could be paused, " << kTries << " times");
    return {};
}

} // namespace

TEST_CASE("Worker: reading a file", "[read-job][worker]") {
    const TempDir dir;
    const std::filesystem::path song = copy_fixture(dir.path(), "tone.flac");
    tag_file(song, distinct_tags(0));

    const std::unique_ptr<Worker> worker = start_worker();
    const std::optional<Received> reply = read_file(*worker, song, 1);
    CAPTURE(error_text(reply));
    REQUIRE(is<msg::FileRead>(reply, 1));
    const std::optional<msg::FileRead> maybe_read = file_read_of(reply);
    REQUIRE(maybe_read.has_value());
    if (!maybe_read) {
        return;
    }
    const msg::FileRead& read = *maybe_read;
    CHECK(worker->process.wait() == 0);

    // What the same functions give in this process.
    const ks::decode::AudioIdentity identity = ks::read_job::test::identity_of(song);
    const ks::tags::Tags tags = ks::read_job::test::tags_of(song, "flac", "flac");
    CHECK(read.hash_low == identity.hash.low);
    CHECK(read.hash_high == identity.hash.high);
    CHECK(read.hash_version == ks::decode::kAudioHashVersion);
    CHECK(read.sample_rate == identity.sample_rate);
    CHECK(read.channels == identity.channels);
    CHECK(read.frames == identity.frames);
    CHECK(read.codec == identity.codec);
    for (const ks::ipc::TagField field : kTagFields) {
        CAPTURE(ks::read_job::test::property_of(field));
        CHECK(read.tags.at(static_cast<std::size_t>(field)) == ks::tags::field(tags, field));
    }
    CHECK(read.tags.at(0) == distinct_tags(0).title);

    const std::vector<LogRecord> records = records_of(*worker);
    CAPTURE(texts_of(records));
    CHECK(has_line(records, LogLevel::Info, "priority lowered"));
    CHECK(has_line(records, LogLevel::Info, "read flac"));
    CHECK(has_line(records, LogLevel::Info,
                   std::format("hash {:016x}{:016x}", identity.hash.high, identity.hash.low)));
    CHECK(stderr_of(*worker).empty());
}

TEST_CASE("Worker: lower priority for library work", "[read-job][worker]") {
    errno = 0;
    const int own = ::getpriority(PRIO_PROCESS, 0);
    REQUIRE(errno == 0);
    const int lowered = std::max(own, 10);

    const std::unique_ptr<Worker> library = start_worker(true);
    // Once it answers, it's running, past lowering its priority.
    REQUIRE(pings(*library, 1));
    CHECK(nice_of(library->process.pid()) == lowered);

    const std::unique_ptr<Worker> decoder = start_worker(false);
    REQUIRE(pings(*decoder, 1));
    CHECK(nice_of(decoder->process.pid()) == own);
}

TEST_CASE("Worker: refusing to read a file", "[read-job][worker]") {
    const TempDir dir;

    SECTION("a file it can't read") {
        const std::filesystem::path notes = dir.path() / "notes.txt";
        std::ofstream{notes} << "These are not the samples you're looking for.\n";
        const std::expected<ks::decode::AudioIdentity, ks::decode::IdentityFailure> refused =
            ks::decode::read_identity(source_for(notes), never);
        REQUIRE(!refused.has_value());
        REQUIRE(std::holds_alternative<ks::decode::Refusal>(refused.error()));

        const std::unique_ptr<Worker> worker = start_worker();
        const std::optional<Received> reply = read_file(*worker, notes, 1);
        REQUIRE(is<msg::Error>(reply, 1));
        CHECK(error_code(reply) == ErrorCode::Refused);
        CHECK(error_text(reply) == std::get<ks::decode::Refusal>(refused.error()).text);
        CHECK(worker->process.wait() == 0);
        const std::vector<LogRecord> records = records_of(*worker);
        CAPTURE(texts_of(records));
        CHECK(has_line(records, LogLevel::Warning, "refused: "));
    }

    SECTION("a ReadFile frame without its descriptor") {
        const std::unique_ptr<Worker> worker = start_worker();
        const Frame bare{.type = static_cast<std::uint16_t>(ks::ipc::MessageType::ReadFile),
                         .request_id = 7,
                         .descriptor_count = 0,
                         .body = {}};
        REQUIRE(worker->socket->send(bare, {}));
        REQUIRE(worker->socket->flush());
        const std::optional<Received> reply = receive(*worker->socket);
        CHECK(is<msg::Error>(reply, 7));
        CHECK(error_code(reply) == ErrorCode::BadMessage);
        CHECK(worker->process.wait() == 0);
    }
}

TEST_CASE("Worker: library jobs only with --library", "[read-job][worker]") {
    SECTION("with --library") {
        const std::unique_ptr<Worker> worker = start_worker(true);
        CHECK(pings(*worker, 1));
        const std::optional<Received> probed = probe(*worker, fixture("tone.flac"), 2);
        CHECK(is<msg::Error>(probed, 2));
        CHECK(error_code(probed) == ErrorCode::NotSupported);

        const std::unique_ptr<Segment> segment = ks::decode::test::make_track_segment();
        const std::vector<int> fds{segment->fd.get()};
        REQUIRE(send(
            *worker->socket,
            Message{.request_id = 3, .body = msg::Decode{.max_frames = ks::ipc::kMaxTrackFrames}},
            fds));
        const std::optional<Received> decoded = receive(*worker->socket);
        CHECK(is<msg::Error>(decoded, 3));
        CHECK(error_code(decoded) == ErrorCode::NotSupported);

        CHECK(pings(*worker, 4));
        const std::optional<Received> reply = read_file(*worker, fixture("tone.flac"), 5);
        CHECK(is<msg::FileRead>(reply, 5));
        CHECK(worker->process.wait() == 0);
    }

    SECTION("without --library") {
        const std::unique_ptr<Worker> worker = start_worker(false);
        CHECK(pings(*worker, 1));
        const std::optional<Received> refused = read_file(*worker, fixture("tone.flac"), 2);
        CHECK(is<msg::Error>(refused, 2));
        CHECK(error_code(refused) == ErrorCode::NotSupported);
        const std::optional<Received> probed = probe(*worker, fixture("tone.flac"), 3);
        CHECK(is<msg::Probed>(probed, 3));
        CHECK(pings(*worker, 4));
        worker->socket.reset();
        CHECK(worker->process.wait() == 0);
    }
}

TEST_CASE("Worker: stopping a read", "[read-job][worker][wall-clock]") {
    const TempDir dir;
    const std::filesystem::path path = dir.path() / "long.wav";
    write_long_wav(path);

    SECTION("SIGTERM while it reads") {
        const std::vector<milliseconds::rep> times = stop_times([&] {
            // A pause can land after the hashing, with nothing sent yet: a
            // worker that replies was paused too late, so it's tried again.
            constexpr int kTries = 20;
            for (int attempt = 0; attempt < kTries; ++attempt) {
                const std::unique_ptr<Worker> worker = pause_while_reading(path);
                const pid_t pid = worker->process.pid();
                const Clock::time_point since = Clock::now();
                REQUIRE(::kill(pid, SIGTERM) == 0);
                REQUIRE(::kill(pid, SIGCONT) == 0);
                const milliseconds took = exit_time(worker->process, since);
                const AfterStop after = after_stop(*worker, kPausedRead);
                if (after == AfterStop::FinishedFirst) {
                    continue;
                }
                CHECK(after == AfterStop::NoReply);
                return took;
            }
            FAIL("the worker had finished hashing when it was paused, " << kTries << " times");
            return milliseconds{};
        });
        CAPTURE(times);
        CHECK(milliseconds{times.back()} <= kStopTime);
    }

    SECTION("the socket closing while it reads") {
        const std::vector<milliseconds::rep> times = stop_times([&] {
            const std::unique_ptr<Worker> worker = pause_while_reading(path);
            const pid_t pid = worker->process.pid();
            worker->socket.reset();
            const Clock::time_point since = Clock::now();
            REQUIRE(::kill(pid, SIGCONT) == 0);
            return exit_time(worker->process, since);
        });
        CAPTURE(times);
        CHECK(milliseconds{times.back()} <= kStopTime);
    }
}

TEST_CASE("Worker: --library on the command line", "[read-job][worker]") {
    const TempDir dir;
    REQUIRE(!dir.path().empty());

    const std::filesystem::path twice_stderr = dir.path() / "twice.txt";
    Process twice =
        start_with_stderr(twice_stderr, {"--supervisor-fd", "3", "--library", "--library"});
    REQUIRE(twice.pid() > 0);
    CHECK(twice.wait() == 2);
    std::ifstream file{twice_stderr};
    std::string first;
    std::getline(file, first);
    CAPTURE(first);
    CHECK(first.starts_with("ks-worker: "));

    // Once is fine: --help after it still prints the usage.
    const std::filesystem::path once_stderr = dir.path() / "once.txt";
    Process once = start_with_stderr(once_stderr, {"--library", "--help"});
    REQUIRE(once.pid() > 0);
    CHECK(once.wait() == 0);
}
