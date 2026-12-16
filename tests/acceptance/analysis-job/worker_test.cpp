// SPDX-License-Identifier: GPL-3.0-or-later
// Acceptance tests for specs/analysis-job/spec.md: ks-worker's analysis job
// (requirements 17 to 21), with the test as its supervisor, and the job's own
// function, analyze_file(), in the test's process. Two [hardware] tests time
// it: they skip themselves except under tools/hardware.sh.

#include <ks/analysis/results.h>
#include <ks/decode/decoder.h>
#include <ks/decode/identity.h>
#include <ks/ipc/analysis_segment.h>
#include <ks/ipc/connection.h>
#include <ks/ipc/fd.h>
#include <ks/ipc/fd_passing.h>
#include <ks/ipc/frame.h>
#include <ks/ipc/log.h>
#include <ks/ipc/messages.h>
#include <ks/ipc/region.h>
#include <ks/ipc/track_segment.h>
#include <ks/supervisor/spawn.h>
#include <ks/worker_app/analyze.h>

#include "analysis_support.h"
#include "decode_support.h"
#include "hardware.h"
#include "processes_support.h"
#include "read_support.h"
#include "wall_clock.h"
#include <catch2/catch_test_macros.hpp>
#include <sys/resource.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <taglib/apetag.h>
#include <taglib/flacfile.h>
#include <taglib/id3v1tag.h>
#include <taglib/mpegfile.h>
#include <taglib/tstring.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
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

namespace fs = std::filesystem;
namespace msg = ks::ipc::msg;
namespace test = ks::analysis_job::test;
using ks::decode::test::make_segment;
using ks::decode::test::open_file;
using ks::decode::test::Segment;
using ks::decode::test::source_for;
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
using ks::ipc::test::TempDir;
using ks::processes::test::error_code;
using ks::processes::test::is;
using ks::processes::test::Process;
using ks::processes::test::receive;
using ks::processes::test::Received;
using ks::processes::test::send;
using ks::read_job::test::never;
using ks::supervisor::Inherit;
using Clock = std::chrono::steady_clock;
using std::chrono::milliseconds;

/// The program under test.
constexpr std::string_view kWorkerPath = KS_WORKER_PATH;

/// How long a stopped worker may take to exit in CI: a deadline that only
/// catches a worker that doesn't stop, which an analysis of the 10-minute
/// WAV takes far longer than (docs/process.md, "Timing: CI and the hardware
/// tier"). The hardware tier checks the 100 ms of requirement 20.
constexpr milliseconds kStopDeadline{5'000};

/// The stop time requirement 20 allows, on the reference machines.
constexpr milliseconds kStopTime{100};

/// A worker started as the supervisor would start it, through a shell that
/// sends its standard error to a file.
struct Worker {
    TempDir dir;
    fs::path stderr_path;
    /// The supervisor's end of the socket pair, non-blocking.
    std::unique_ptr<Connection> socket;
    /// The log segment, mapped read-write.
    std::unique_ptr<Segment> log;
    Process process;
};

/// The shell command that runs "$@" with standard error appended to "$0".
constexpr std::string_view kWithStderr = R"(exec "$@" 2>>"$0")";

/// Starts a worker with its socket at 3 and a log segment at 4, and
/// `--library` if `library`.
std::unique_ptr<Worker> start_worker(bool library = true) {
    auto worker = std::make_unique<Worker>();
    REQUIRE(!worker->dir.path().empty());
    worker->stderr_path = worker->dir.path() / "stderr.txt";
    std::expected<std::pair<Fd, Fd>, std::error_code> pair = ks::ipc::socket_pair();
    REQUIRE(pair.has_value());
    worker->log =
        make_segment(SegmentKind::Log, ks::ipc::kLogLayoutVersion, ks::ipc::kLogSegmentSize);
    const std::vector<Inherit> fds{{.parent = pair->second.get(), .child = 3},
                                   {.parent = worker->log->fd.get(), .child = 4}};
    std::vector<std::string> args{"-c",
                                  std::string{kWithStderr},
                                  worker->stderr_path.string(),
                                  std::string{kWorkerPath},
                                  "--supervisor-fd",
                                  "3",
                                  "--log-fd",
                                  "4"};
    if (library) {
        args.emplace_back("--library");
    }
    worker->process = ks::processes::test::start("/bin/sh", args, fds);
    REQUIRE(worker->process.pid() > 0);
    // Only the worker holds its end now, so the test sees it close.
    pair->second.reset();
    REQUIRE(ks::ipc::test::set_nonblocking(pair->first.get()));
    worker->socket = std::make_unique<Connection>(std::move(pair->first));
    return worker;
}

/// What the worker wrote to standard error.
std::string stderr_of(const Worker& worker) {
    std::ifstream file{worker.stderr_path};
    return {std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{}};
}

/// Sends an Analyze for the file at `path`, with `segment`, and request ID
/// `id`. The reply isn't read.
void send_analyze(Worker& worker, const fs::path& path, int segment, std::uint32_t id) {
    const Fd file = open_file(path);
    REQUIRE(file.get() >= 0);
    const std::array<int, 2> fds{file.get(), segment};
    REQUIRE(send(*worker.socket, Message{.request_id = id, .body = msg::Analyze{}}, fds));
}

/// How long a test waits for an analysis's reply. Only a hang should reach
/// it: under a sanitizer, on a busy macOS runner, a 20-second click track
/// takes longer than receive()'s 5 s.
constexpr milliseconds kReplyDeadline{120'000};

/// Waits up to `deadline` for the worker's reply.
std::optional<Received> reply_of(Worker& worker, milliseconds deadline = kReplyDeadline) {
    std::optional<Received> reply;
    static_cast<void>(ks::processes::test::eventually(
        [&] {
            reply = receive(*worker.socket);
            return reply.has_value();
        },
        deadline));
    return reply;
}

/// Sends an Analyze, and returns the reply.
std::optional<Received> analyze(Worker& worker, const fs::path& path, int segment,
                                std::uint32_t id) {
    send_analyze(worker, path, segment, id);
    return reply_of(worker);
}

/// The Analyzed's summary in `received`, or nothing if it isn't one.
std::optional<msg::Analysis> analyzed_of(const std::optional<Received>& received) {
    if (!received) {
        return std::nullopt;
    }
    const auto* const analyzed = std::get_if<msg::Analyzed>(&received->message.body);
    if (analyzed == nullptr) {
        return std::nullopt;
    }
    return analyzed->analysis;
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

/// A record's text, with its length clamped to the record.
std::string text_of(const LogRecord& record) {
    const std::size_t length = std::min<std::uint64_t>(record.length, ks::ipc::kLogTextSize);
    const std::span<const std::uint8_t> bytes = std::span{record.text}.first(length);
    return std::string{bytes.begin(), bytes.end()};
}

/// The lines in the worker's log segment, as text, each with its level.
std::vector<std::pair<std::uint64_t, std::string>> lines_of(const Worker& worker) {
    auto* const segment = worker.log->region->at<LogSegment>(ks::ipc::kSegmentHeaderSize);
    REQUIRE(segment != nullptr);
    LogReader reader{*segment};
    std::vector<std::pair<std::uint64_t, std::string>> lines;
    while (const std::optional<LogRecord> record = reader.next()) {
        lines.emplace_back(record->level, text_of(*record));
    }
    return lines;
}

/// True if a line in `lines` is at `level` and contains `phrase`.
bool has_line(const std::vector<std::pair<std::uint64_t, std::string>>& lines, LogLevel level,
              std::string_view phrase) {
    return std::ranges::any_of(lines, [&](const auto& line) {
        return line.first == static_cast<std::uint64_t>(level) && line.second.contains(phrase);
    });
}

/// True if the socket has nothing to read yet, and is still open.
bool nothing_sent(Worker& worker) {
    const std::expected<std::optional<ks::ipc::ReceivedFrame>, ks::ipc::ConnectionFailure> frame =
        worker.socket->receive();
    return frame.has_value() && !frame->has_value();
}

/// True if the socket closes, or fails, within 5 s, with no frame on it
/// first: the worker didn't reply.
bool closes_without_reply(Worker& worker) {
    const Clock::time_point deadline = Clock::now() + milliseconds{5'000};
    while (Clock::now() < deadline) {
        const std::expected<std::optional<ks::ipc::ReceivedFrame>, ks::ipc::ConnectionFailure>
            received = worker.socket->receive();
        if (!received) {
            return true;
        }
        if (received->has_value()) {
            return false;
        }
        static_cast<void>(ks::ipc::test::wait_readable(worker.socket->socket(), 100));
    }
    return false;
}

/// A worker analyzing the 10-minute WAV at `path` into `segment`, paused
/// with SIGSTOP partway: after a moment's work, before it has replied, as
/// "Worker: stopping a read" pauses a read. Tries again with half the wait,
/// down to 250 us, up to 20 times.
std::unique_ptr<Worker> pause_while_analyzing(const fs::path& path, int segment) {
    constexpr int kTries = 20;
    constexpr std::chrono::microseconds kShortestWait{250};
    std::chrono::microseconds wait{50'000};
    for (int attempt = 0; attempt < kTries; ++attempt) {
        std::unique_ptr<Worker> worker = start_worker();
        REQUIRE(pings(*worker, 1));
        send_analyze(*worker, path, segment, 2);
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
    FAIL("the worker analyzed the whole file before it could be paused, " << kTries << " times");
    return {};
}

/// How a paused worker is told to stop.
enum class StopBy : std::uint8_t { Signal, Close };

/// Stops a worker paused by pause_while_analyzing(), as `how` says, and
/// returns how long it took to exit, from the signal or the close. It must
/// exit with status 0 within kStopDeadline, without replying.
milliseconds stop_paused(Worker& worker, StopBy how) {
    const pid_t pid = worker.process.pid();
    Clock::time_point since;
    if (how == StopBy::Signal) {
        since = Clock::now();
        REQUIRE(::kill(pid, SIGTERM) == 0);
        REQUIRE(::kill(pid, SIGCONT) == 0);
    } else {
        worker.socket.reset();
        since = Clock::now();
        REQUIRE(::kill(pid, SIGCONT) == 0);
    }
    const std::optional<int> status = worker.process.wait(kStopDeadline);
    const auto took = std::chrono::duration_cast<milliseconds>(Clock::now() - since);
    REQUIRE(status.has_value());
    CHECK(status == 0);
    if (how == StopBy::Signal) {
        CHECK(closes_without_reply(worker));
    }
    return took;
}

/// Writes a sparse 16-bit stereo WAV at 44.1 kHz, `seconds` long, holding
/// silence but for a click every half second: only the clicks take room on
/// the disk.
void write_sparse_clicks(const fs::path& path, std::uint64_t seconds) {
    const std::uint64_t frames = seconds * 44'100;
    const std::vector<char> header = ks::decode::test::wav_header(44'100, 2, 1, 16, frames);
    {
        std::ofstream file{path, std::ios::binary};
        file.write(header.data(), static_cast<std::streamsize>(header.size()));
        REQUIRE(file.good());
    }
    fs::resize_file(path, header.size() + (frames * 4));
    const test::Signal click = test::click_track(120.0, 0.0, 0.03, 44'100);
    const std::vector<std::int16_t> samples = ks::decode::test::to_s16(click.samples);
    std::fstream file{path, std::ios::binary | std::ios::in | std::ios::out};
    for (std::uint64_t frame = 0; frame + 1'323 < frames; frame += 22'050) {
        file.seekp(static_cast<std::streamoff>(header.size() + (frame * 4)));
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): ostream writes chars
        file.write(reinterpret_cast<const char*>(samples.data()),
                   static_cast<std::streamsize>(samples.size() * sizeof(std::int16_t)));
    }
    REQUIRE(file.good());
}

/// A source that fails with EIO from byte `at` on.
std::unique_ptr<ks::decode::Source> failing_at(const fs::path& path, std::uint64_t at) {
    return std::make_unique<ks::decode::test::FailingSource>(source_for(path), at);
}

/// The failure analyze_file() gives for `source` and `segment`, which must
/// fail.
ks::worker_app::ReadFailure failure_of(std::unique_ptr<ks::decode::Source> source,
                                       std::span<std::byte> segment) {
    const std::expected<ks::worker_app::AnalyzeResult, ks::worker_app::ReadFailure> result =
        ks::worker_app::analyze_file(std::move(source), segment, never);
    REQUIRE_FALSE(result.has_value());
    return result.error();
}

/// The hash analyze_file() reports for the file at `path`.
ks::decode::AudioHash analysis_hash(const fs::path& path) {
    const std::unique_ptr<Segment> segment = test::make_analysis_segment();
    const std::expected<ks::worker_app::AnalyzeResult, ks::worker_app::ReadFailure> result =
        ks::worker_app::analyze_file(source_for(path), segment->region->bytes(), never);
    CAPTURE(result ? std::string{} : result.error().text);
    REQUIRE(result.has_value());
    CHECK(result->analysis.hash_version == ks::decode::kAudioHashVersion);
    return {.low = result->analysis.hash_low, .high = result->analysis.hash_high};
}

/// A copy of the MP3 fixture in `dir`, named `name`, with an ID3v1 tag, an
/// APEv2 tag, or both, at its end.
fs::path mp3_with_end_tags(const fs::path& dir, std::string_view name, bool id3v1, bool ape) {
    const fs::path copy = ks::read_job::test::copy_fixture(dir, "tone.mp3", name);
    TagLib::MPEG::File file{copy.c_str()};
    REQUIRE(file.isValid());
    int types = TagLib::MPEG::File::NoTags;
    if (id3v1) {
        file.ID3v1Tag(true)->setTitle(TagLib::String{"ID3v1 title"});
        types |= TagLib::MPEG::File::ID3v1;
    }
    if (ape) {
        file.APETag(true)->setTitle(TagLib::String{"APE title"});
        types |= TagLib::MPEG::File::APE;
    }
    REQUIRE(file.save(types, TagLib::File::StripNone));
    return copy;
}

/// A worker's peak resident memory in bytes, from wait4()'s rusage.
std::uint64_t peak_bytes(const rusage& usage) {
    // NOLINTBEGIN(cppcoreguidelines-pro-type-union-access): glibc's rusage
#ifdef __APPLE__
    return static_cast<std::uint64_t>(usage.ru_maxrss);
#else
    return static_cast<std::uint64_t>(usage.ru_maxrss) * 1'024;
#endif
    // NOLINTEND(cppcoreguidelines-pro-type-union-access)
}

} // namespace

TEST_CASE("Worker: analyzing a file", "[analysis-job][worker]") {
    const TempDir dir;
    const fs::path path = dir.path() / "clicks.wav";
    test::write_wav(path, test::click_track(126.0, 0.25, 20.0, 44'100));
    const std::unique_ptr<Segment> segment = test::make_analysis_segment();

    const std::unique_ptr<Worker> worker = start_worker();
    const std::optional<Received> reply = analyze(*worker, path, segment->fd.get(), 1);
    CAPTURE(error_text(reply));
    REQUIRE(is<msg::Analyzed>(reply, 1));
    const std::optional<msg::Analysis> summary = analyzed_of(reply);
    REQUIRE(summary.has_value());
    if (!summary) {
        return;
    }
    CHECK(worker->process.wait() == 0);

    // What the same analysis, and the read job's hash, give in this process.
    const ks::analysis::Analysis expected = test::analyze(test::decoded(path));
    const ks::decode::AudioIdentity identity = ks::read_job::test::identity_of(path);
    CHECK(*summary == test::summary_of(expected, 44'100, identity));
    CHECK(test::beats_in(*segment->region, summary->beats) == expected.beats);
    CHECK(test::points_in(*segment->region, summary->points) == expected.waveform.points);

    const auto lines = lines_of(*worker);
    CAPTURE(lines);
    CHECK(has_line(lines, LogLevel::Info, "analyzed "));
    CHECK(stderr_of(*worker).empty());
}

TEST_CASE("Worker: an analysis reports the audio hash", "[analysis-job][worker]") {
    const TempDir dir;
    std::vector<fs::path> files;
    files.reserve(ks::read_job::test::kFixtures.size() + 4);
    for (const ks::read_job::test::Fixture& fixture : ks::read_job::test::kFixtures) {
        files.push_back(ks::read_job::test::fixture(fixture.name));
    }
    files.push_back(mp3_with_end_tags(dir.path(), "id3v1.mp3", true, false));
    files.push_back(mp3_with_end_tags(dir.path(), "ape.mp3", false, true));
    files.push_back(mp3_with_end_tags(dir.path(), "both.mp3", true, true));
    {
        const fs::path flac =
            ks::read_job::test::copy_fixture(dir.path(), "tone.flac", "id3v1.flac");
        TagLib::FLAC::File file{flac.c_str()};
        REQUIRE(file.isValid());
        file.ID3v1Tag(true)->setTitle(TagLib::String{"ID3v1 title"});
        REQUIRE(file.save());
        files.push_back(flac);
    }
    for (const fs::path& file : files) {
        CAPTURE(file.filename());
        const ks::decode::AudioIdentity identity = ks::read_job::test::identity_of(file);
        const ks::decode::AudioHash hash = analysis_hash(file);
        CHECK(hash.low == identity.hash.low);
        CHECK(hash.high == identity.hash.high);
    }
}

TEST_CASE("Worker: refusing to analyze a file", "[analysis-job][worker]") {
    const TempDir dir;
    const fs::path notes = dir.path() / "notes.txt";
    std::ofstream{notes} << "These are not the samples you're looking for.\n";

    SECTION("in the job's own function") {
        const std::unique_ptr<Segment> segment = test::make_analysis_segment();
        const std::span<std::byte> bytes = segment->region->bytes();

        CHECK(failure_of(source_for(notes), bytes).code == ErrorCode::Refused);

        // Longer than a track can be: a sparse 8-bit mono WAV at 8 kHz.
        const fs::path long_path = dir.path() / "long.wav";
        constexpr std::uint64_t kFrames = ks::ipc::kMaxTrackFrames + 1;
        const std::vector<char> header = ks::decode::test::wav_header(8'000, 1, 1, 8, kFrames);
        {
            std::ofstream file{long_path, std::ios::binary};
            file.write(header.data(), static_cast<std::streamsize>(header.size()));
            REQUIRE(file.good());
        }
        fs::resize_file(long_path, header.size() + kFrames);
        const std::expected<ks::decode::Decoder, ks::decode::Refusal> refused =
            ks::decode::Decoder::open(source_for(long_path));
        REQUIRE_FALSE(refused.has_value());
        const ks::worker_app::ReadFailure too_long = failure_of(source_for(long_path), bytes);
        CHECK(too_long.code == ErrorCode::Refused);
        CHECK(too_long.text == refused.error().text);

        // A drive that fails halfway is nothing to do with the file.
        const fs::path clicks = dir.path() / "clicks.wav";
        test::write_wav(clicks, test::click_track(120.0, 0.25, 10.0, 44'100));
        const ks::worker_app::ReadFailure failed =
            failure_of(failing_at(clicks, fs::file_size(clicks) / 2), bytes);
        CHECK(failed.code == ErrorCode::Unavailable);
        CHECK(failed.text.starts_with("can't read the file now: "));

        // A segment too small is the supervisor's fault.
        const ks::worker_app::ReadFailure small =
            failure_of(source_for(clicks), bytes.first(ks::ipc::kAnalysisSegmentSize - 1));
        CHECK(small.code == ErrorCode::Unavailable);
    }

    SECTION("a file it can't read") {
        const std::unique_ptr<Segment> segment = test::make_analysis_segment();
        const std::unique_ptr<Worker> worker = start_worker();
        const std::optional<Received> reply = analyze(*worker, notes, segment->fd.get(), 1);
        REQUIRE(is<msg::Error>(reply, 1));
        CHECK(error_code(reply) == ErrorCode::Refused);
        CHECK(worker->process.wait() == 0);
        const auto lines = lines_of(*worker);
        CAPTURE(lines);
        CHECK(has_line(lines, LogLevel::Warning, "refused: "));
    }

    SECTION("a segment of the wrong kind, or too small") {
        const fs::path clicks = dir.path() / "clicks.wav";
        test::write_wav(clicks, test::click_track(120.0, 0.25, 10.0, 44'100));
        const std::unique_ptr<Segment> log = make_segment(
            SegmentKind::Log, ks::ipc::kLogLayoutVersion, ks::ipc::kAnalysisSegmentSize);
        const std::unique_ptr<Segment> small =
            make_segment(SegmentKind::Analysis, ks::ipc::kAnalysisLayoutVersion, 1U << 20U);
        for (const Segment* segment : {log.get(), small.get()}) {
            const std::unique_ptr<Worker> worker = start_worker();
            const std::optional<Received> reply = analyze(*worker, clicks, segment->fd.get(), 1);
            CAPTURE(error_text(reply));
            REQUIRE(is<msg::Error>(reply, 1));
            CHECK(error_code(reply) == ErrorCode::Unavailable);
            CHECK(worker->process.wait() == 0);
        }
    }

    SECTION("an Analyze frame with one descriptor") {
        const std::unique_ptr<Worker> worker = start_worker();
        const Fd file = open_file(notes);
        const std::array<int, 1> fds{file.get()};
        const Frame short_one{.type = static_cast<std::uint16_t>(ks::ipc::MessageType::Analyze),
                              .request_id = 7,
                              .descriptor_count = 1,
                              .body = {}};
        REQUIRE(worker->socket->send(short_one, fds));
        REQUIRE(worker->socket->flush());
        const std::optional<Received> reply = receive(*worker->socket);
        CHECK(is<msg::Error>(reply, 7));
        CHECK(error_code(reply) == ErrorCode::BadMessage);
        CHECK(worker->process.wait() == 0);
    }
}

TEST_CASE("Worker: analysis only with --library", "[analysis-job][worker]") {
    const TempDir dir;
    const fs::path clicks = dir.path() / "clicks.wav";
    test::write_wav(clicks, test::click_track(120.0, 0.25, 5.0, 44'100));

    SECTION("without --library") {
        const std::unique_ptr<Segment> segment = test::make_analysis_segment();
        const std::unique_ptr<Worker> worker = start_worker(false);
        CHECK(pings(*worker, 1));
        const std::optional<Received> refused = analyze(*worker, clicks, segment->fd.get(), 2);
        CHECK(is<msg::Error>(refused, 2));
        CHECK(error_code(refused) == ErrorCode::NotSupported);

        const Fd file = open_file(clicks);
        const std::array<int, 1> fds{file.get()};
        REQUIRE(send(*worker->socket, Message{.request_id = 3, .body = msg::Probe{}}, fds));
        CHECK(is<msg::Probed>(receive(*worker->socket), 3));
        worker->socket.reset();
        CHECK(worker->process.wait() == 0);
    }

    SECTION("with --library") {
        const std::unique_ptr<Segment> segment = test::make_analysis_segment();
        const std::unique_ptr<Worker> worker = start_worker(true);
        const Fd file = open_file(clicks);
        const std::array<int, 1> fds{file.get()};
        REQUIRE(send(*worker->socket, Message{.request_id = 1, .body = msg::Probe{}}, fds));
        const std::optional<Received> probed = receive(*worker->socket);
        CHECK(is<msg::Error>(probed, 1));
        CHECK(error_code(probed) == ErrorCode::NotSupported);
        CHECK(pings(*worker, 2));
        CHECK(is<msg::Analyzed>(analyze(*worker, clicks, segment->fd.get(), 3), 3));
        CHECK(worker->process.wait() == 0);
    }
}

TEST_CASE("Worker: stopping an analysis", "[analysis-job][worker]") {
    const TempDir dir;
    const fs::path path = dir.path() / "long.wav";
    ks::decode::test::write_long_wav(path);
    const std::unique_ptr<Segment> segment = test::make_analysis_segment();

    SECTION("SIGTERM while it analyzes") {
        const std::unique_ptr<Worker> worker = pause_while_analyzing(path, segment->fd.get());
        static_cast<void>(stop_paused(*worker, StopBy::Signal));
    }

    SECTION("the socket closing while it analyzes") {
        const std::unique_ptr<Worker> worker = pause_while_analyzing(path, segment->fd.get());
        static_cast<void>(stop_paused(*worker, StopBy::Close));
    }
}

TEST_CASE("Worker: stopping an analysis in time", "[analysis-job][worker][hardware]") {
    ks::test::hardware_test_only();
    const TempDir dir;
    const fs::path path = dir.path() / "long.wav";
    ks::decode::test::write_long_wav(path);
    const std::unique_ptr<Segment> segment = test::make_analysis_segment();

    // The slowest of three stops each way.
    for (const StopBy how : {StopBy::Signal, StopBy::Close}) {
        milliseconds slowest{0};
        for (int i = 0; i < 3; ++i) {
            const std::unique_ptr<Worker> worker = pause_while_analyzing(path, segment->fd.get());
            slowest = std::max(slowest, stop_paused(*worker, how));
        }
        const std::string_view name = how == StopBy::Signal ? "analysis stop by signal"
                                                            : "analysis stop by closing the socket";
        ks::test::report_measurement(name, static_cast<double>(slowest.count()), "ms",
                                     static_cast<double>(kStopTime.count()));
        CHECK(slowest <= kStopTime);
    }
}

TEST_CASE("Worker: analysis streams", "[analysis-job][worker]") {
    if (ks::test::kSanitized) {
        SKIP("a sanitizer's allocator holds freed memory, so its peak says nothing");
    }
    const TempDir dir;
    const fs::path path = dir.path() / "hour.wav";
    // 60 minutes: 1.2 GiB decoded, as interleaved stereo floats.
    write_sparse_clicks(path, 3'600);
    const std::unique_ptr<Segment> segment = test::make_analysis_segment();

    const std::unique_ptr<Worker> worker = start_worker();
    send_analyze(*worker, path, segment->fd.get(), 1);
    // The job takes a while: wait for the reply for up to 10 minutes.
    const std::optional<Received> reply = reply_of(*worker, milliseconds{600'000});
    CAPTURE(error_text(reply));
    REQUIRE(is<msg::Analyzed>(reply, 1));

    // Reap it here, for its own rusage.
    rusage usage{};
    int status = 0;
    pid_t reaped = ::wait4(worker->process.pid(), &status, 0, &usage);
    while (reaped == -1 && errno == EINTR) {
        reaped = ::wait4(worker->process.pid(), &status, 0, &usage);
    }
    REQUIRE(reaped == worker->process.pid());
    CHECK(WIFEXITED(status));
    const std::uint64_t peak = peak_bytes(usage);
    CAPTURE(peak);
    CHECK(peak < std::uint64_t{128} * 1'024 * 1'024);
}

TEST_CASE("Worker: analysis time", "[analysis-job][worker][hardware]") {
    ks::test::hardware_test_only();
    const TempDir dir;
    const fs::path path = dir.path() / "six-minutes.wav";
    const test::Signal clicks = test::click_track(124.0, 0.25, 360.0, 44'100);
    ks::decode::test::write_wav_s16(path, 44'100, 2, ks::decode::test::to_s16(clicks.samples));
    const std::unique_ptr<Segment> segment = test::make_analysis_segment();

    const std::unique_ptr<Worker> worker = start_worker();
    REQUIRE(pings(*worker, 1));
    const Clock::time_point since = Clock::now();
    send_analyze(*worker, path, segment->fd.get(), 2);
    const std::optional<Received> reply = reply_of(*worker);
    const auto took = std::chrono::duration_cast<milliseconds>(Clock::now() - since);
    REQUIRE(is<msg::Analyzed>(reply, 2));
    ks::test::report_measurement("analysis of a 6-minute track", static_cast<double>(took.count()),
                                 "ms", 10'000.0);
    CHECK(took <= milliseconds{10'000});
}
