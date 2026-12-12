// SPDX-License-Identifier: GPL-3.0-or-later
// Acceptance tests for specs/library-jobs/spec.md: kool_spin's library queue
// and worker pool (requirements 1 to 15), with ks_fake_library_worker, or
// ks-worker, as its worker.

#include <ks/decode/decoder.h>
#include <ks/decode/identity.h>
#include <ks/ipc/connection.h>
#include <ks/ipc/fd.h>
#include <ks/ipc/messages.h>
#include <ks/ipc/runtime_dir.h>
#include <ks/tags/tags.h>

#include "jobs_support.h"
#include "logs_support.h"
#include "processes_support.h"
#include "read_support.h"
#include "restart_support.h"
#include "rings_support.h"
#include "tracks_support.h"
#include <catch2/catch_test_macros.hpp>
#include <fcntl.h>
#include <sys/types.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <regex>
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
using ks::client_rings::test::ClientRing;
using ks::ipc::Fd;
using ks::ipc::kMaxClientLibraryJobs;
using ks::library_jobs::test::Answers;
using ks::library_jobs::test::answers;
using ks::library_jobs::test::contents;
using ks::library_jobs::test::eventually;
using ks::library_jobs::test::FakeJob;
using ks::library_jobs::test::gone;
using ks::library_jobs::test::held_jobs;
using ks::library_jobs::test::kFakeLibraryWorkerPath;
using ks::library_jobs::test::make_job;
using ks::library_jobs::test::Milliseconds;
using ks::library_jobs::test::next_outcome;
using ks::library_jobs::test::only_started;
using ks::library_jobs::test::outcome;
using ks::library_jobs::test::send_read;
using ks::library_jobs::test::send_reads;
using ks::library_jobs::test::settled;
using ks::library_jobs::test::started;
using ks::library_jobs::test::write_silence;
using ks::logs::test::read_lines;
using ks::processes::test::exists;
using ks::track_loading::test::DeckView;
using ks::track_loading::test::file_loaded;
using ks::track_loading::test::join;
using ks::track_loading::test::kWorkerPath;
using ks::track_loading::test::load;
using ks::track_loading::test::open_ring;
using ks::track_loading::test::Session;
using ks::track_loading::test::set_playing;
using ks::track_loading::test::TrackClient;

/// The most ReadFiles all clients together may have waiting (requirement 1).
constexpr std::size_t kMostJobs = 64;

/// What read_identity() and read_tags() find in the file at `path`, in this
/// process, as a worker would send it.
msg::FileRead expected_read(const fs::path& path) {
    const ks::decode::AudioIdentity identity = ks::read_job::test::identity_of(path);
    const ks::tags::Tags tags =
        ks::read_job::test::tags_of(path, identity.container, identity.codec);
    msg::FileRead read{.hash_low = identity.hash.low,
                       .hash_high = identity.hash.high,
                       .hash_version = ks::decode::kAudioHashVersion,
                       .sample_rate = identity.sample_rate,
                       .channels = identity.channels,
                       .frames = identity.frames,
                       .codec = identity.codec,
                       .tags = {}};
    std::size_t index = 0;
    for (std::string& tag : read.tags) {
        tag = ks::tags::field(tags, static_cast<ks::ipc::TagField>(index));
        ++index;
    }
    return read;
}

/// Plays or pauses deck `deck` through `ring`, and waits until it shows.
void play(const TrackClient& client, ClientRing& ring, std::uint32_t deck, bool playing,
          std::uint64_t sequence) {
    REQUIRE(ring.push(set_playing(deck, playing, sequence)));
    DeckView last;
    REQUIRE(ks::track_loading::test::deck_shows(
        *client.decks, deck, [&](const DeckView& view) { return view.playing == playing; }, last));
}

/// The request IDs' outcomes in `all`, in order.
std::vector<std::string> outcomes(const Answers& all, const std::vector<std::uint32_t>& ids) {
    std::vector<std::string> result;
    result.reserve(ids.size());
    for (const std::uint32_t id : ids) {
        result.push_back(outcome(all, id));
    }
    return result;
}

/// The outcomes of `count` held jobs named `<name>0` and on, once let go.
std::vector<std::string> all_read(const std::string& name, std::size_t count) {
    std::vector<std::string> result;
    result.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        result.push_back("read: " + name + std::to_string(i));
    }
    return result;
}

/// True if a line of `lines` contains every one of `phrases`.
bool has_line(const std::vector<std::string>& lines, const std::vector<std::string>& phrases) {
    return std::ranges::any_of(lines, [&](const std::string& line) {
        return std::ranges::all_of(phrases, [&](const std::string& phrase) {
            return line.find(phrase) != std::string::npos;
        });
    });
}

/// The process state in /proc/<pid>/stat, such as 'Z', or '\0' if it's gone.
[[maybe_unused]] char state_of(pid_t pid) {
    const std::string text = contents("/proc/" + std::to_string(pid) + "/stat");
    const std::size_t name_end = text.rfind(')');
    return name_end != std::string::npos && name_end + 2 < text.size() ? text[name_end + 2] : '\0';
}

/// What the summary lines in a kool_spin.log add up to.
struct Summary {
    std::uint64_t read = 0;
    std::uint64_t refused = 0;
    std::uint64_t unavailable = 0;
};

Summary summary_of(const std::vector<std::string>& lines) {
    static const std::regex kPattern{
        R"(library jobs: (\d+) read, (\d+) refused, (\d+) unavailable$)"};
    Summary sum;
    for (const std::string& line : lines) {
        std::smatch match;
        if (std::regex_search(line, match, kPattern)) {
            sum.read += std::stoull(match[1].str());
            sum.refused += std::stoull(match[2].str());
            sum.unavailable += std::stoull(match[3].str());
        }
    }
    return sum;
}

/// What a load's `answer` was, for a failure's message: its body's type, as
/// its index in ipc::Message's variant, with an Error's code and text.
std::string describe(const std::optional<ks::processes::test::Received>& answer) {
    if (!answer) {
        return "nothing within 5 s, or an answer to another request";
    }
    std::string text = "request " + std::to_string(answer->message.request_id) + ", body type " +
                       std::to_string(answer->message.body.index());
    if (const auto* const error = std::get_if<msg::Error>(&answer->message.body)) {
        text += ": Error " + std::to_string(static_cast<int>(error->code)) + ", " + error->text;
    }
    return text;
}

} // namespace

TEST_CASE("Library jobs: reading files", "[supervisor][library-jobs]") {
    const Session session{kWorkerPath};
    TrackClient client = join(session, "reader");
    const fs::path file = ks::read_job::test::copy_fixture(session.dir(), "tone.flac");
    ks::read_job::test::tag_file(file, ks::read_job::test::distinct_tags());
    const msg::FileRead expected = expected_read(file);

    const std::uint32_t one = send_read(client, file);
    const Answers first = answers(client, 1);
    CAPTURE(outcome(first, one), contents(session.kool_spin_log()));
    REQUIRE(first.contains(one));
    CHECK(first.at(one).body == decltype(first.at(one).body){expected});

    std::vector<std::uint32_t> ids;
    ids.reserve(kMaxClientLibraryJobs);
    for (std::size_t i = 0; i < kMaxClientLibraryJobs; ++i) {
        ids.push_back(send_read(client, file));
    }
    const Answers all = answers(client, ids.size());
    REQUIRE(all.size() == ids.size());
    for (const std::uint32_t id : ids) {
        CAPTURE(id, outcome(all, id));
        REQUIRE(all.contains(id));
        CHECK(all.at(id).body == decltype(all.at(id).body){expected});
    }
    // And nothing more.
    CHECK(settled(client));
}

TEST_CASE("Library jobs: what is refused", "[supervisor][library-jobs]") {
    const Session session{kWorkerPath};
    TrackClient client = join(session, "refused");
    const fs::path file = ks::read_job::test::copy_fixture(session.dir(), "tone.flac");

    SECTION("a descriptor that could write the file") {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg): open() is variadic
        const Fd writable{::open(file.c_str(), O_RDWR | O_CLOEXEC)};
        REQUIRE(writable.get() >= 0);
        CHECK(next_outcome(client, send_read(client, writable.get())).starts_with("refused: "));
    }

    SECTION("before Hello") {
        std::expected<ks::ipc::Connection, std::error_code> early =
            ks::processes::test::connect(session.dir());
        REQUIRE(early.has_value());
        const Fd readable = ks::decode::test::open_file(file);
        const std::array<int, 1> fds{readable.get()};
        REQUIRE(ks::processes::test::send(
            *early, ks::ipc::Message{.request_id = 1, .body = msg::ReadFile{}}, fds));
        CHECK(ks::processes::test::closes(*early));
    }

    SECTION("what isn't an audio file") {
        const fs::path text = session.dir() / "notes.txt";
        ks::logs::test::write_file(text, "not music\n");
        CHECK(next_outcome(client, send_read(client, text)).starts_with("refused: "));

        const Fd directory = ks::decode::test::open_file(session.dir());
        REQUIRE(directory.get() >= 0);
        CHECK(next_outcome(client, send_read(client, directory.get())).starts_with("refused: "));

        std::array<int, 2> ends{-1, -1};
        REQUIRE(::pipe(ends.data()) == 0);
        const Fd read_end{ends[0]};
        const Fd write_end{ends[1]};
        CHECK(next_outcome(client, send_read(client, read_end.get())).starts_with("refused: "));
    }

    // The client is still connected, and the next file is read.
    CHECK(settled(client));
    CHECK(next_outcome(client, send_read(client, file)).starts_with("read: "));
}

TEST_CASE("Library jobs: the caps", "[supervisor][library-jobs]") {
    const Session session{kFakeLibraryWorkerPath, {"--library-workers", "4"}};

    SECTION("a client's") {
        TrackClient client = join(session, "greedy");
        const std::vector<FakeJob> jobs = held_jobs(session.dir(), "job", kMaxClientLibraryJobs);
        const std::vector<std::uint32_t> ids = send_reads(client, jobs);
        const FakeJob extra = make_job(session.dir(), "extra");
        CHECK(next_outcome(client, send_read(client, extra.file)).starts_with("unavailable: "));
        for (const FakeJob& job : jobs) {
            job.let_go();
        }
        CHECK(outcomes(answers(client, ids.size()), ids) == all_read("job", ids.size()));
        CHECK_FALSE(extra.worker().has_value());
    }

    SECTION("everyone's") {
        std::vector<TrackClient> clients;
        std::vector<std::vector<FakeJob>> jobs;
        std::vector<std::vector<std::uint32_t>> ids;
        for (std::size_t i = 0; i < kMostJobs / kMaxClientLibraryJobs; ++i) {
            const std::string name = "client" + std::to_string(i) + "-";
            clients.push_back(join(session, name));
            jobs.push_back(held_jobs(session.dir(), name, kMaxClientLibraryJobs));
            ids.push_back(send_reads(clients.back(), jobs.back()));
            // Two connections aren't ordered: this one's are all in.
            REQUIRE(settled(clients.back()));
        }
        TrackClient late = join(session, "late");
        const FakeJob extra = make_job(session.dir(), "extra", {.end = "read extra"});
        CHECK(next_outcome(late, send_read(late, extra.file)).starts_with("unavailable: "));

        // Once one has been answered, another is taken.
        jobs.front().front().let_go();
        CHECK(next_outcome(clients.front(), ids.front().front()) == "read: client0-0");
        const std::uint32_t taken = send_read(late, extra.file);
        REQUIRE(settled(late));
        for (const std::vector<FakeJob>& some : jobs) {
            for (const FakeJob& job : some) {
                job.let_go();
            }
        }
        CHECK(next_outcome(late, taken) == "read: extra");
    }
}

TEST_CASE("Library jobs: the pool", "[supervisor][library-jobs]") {
    const Session session{kFakeLibraryWorkerPath, {"--library-workers", "3"}};
    TrackClient client = join(session, "pool");
    const std::vector<FakeJob> jobs = held_jobs(session.dir(), "job", 8);
    const std::vector<std::uint32_t> ids = send_reads(client, jobs);

    std::vector<std::size_t> expected{0, 1, 2};
    CHECK(only_started(jobs, expected));
    // Each one let go makes room for the next in line, whichever it was.
    for (const std::size_t done : {1U, 0U, 3U, 2U, 5U}) {
        CAPTURE(done);
        jobs[done].let_go();
        expected.push_back(expected.size());
        CHECK(only_started(jobs, expected));
    }
    for (const FakeJob& job : jobs) {
        job.let_go();
    }
    CHECK(outcomes(answers(client, ids.size()), ids) == all_read("job", ids.size()));
}

TEST_CASE("Library jobs: one while a deck plays", "[supervisor][library-jobs]") {
    const Session session{kFakeLibraryWorkerPath, {"--library-workers", "3"}};
    TrackClient client = join(session, "playing");
    ClientRing ring = open_ring(client);
    REQUIRE(file_loaded(load(client, 0, write_silence(session.dir(), "long.wav"))).has_value());
    play(client, ring, 0, true, 1);

    const std::vector<FakeJob> jobs = held_jobs(session.dir(), "job", 4);
    const std::vector<std::uint32_t> ids = send_reads(client, jobs);
    CHECK(only_started(jobs, {0}));

    play(client, ring, 0, false, 2);
    CHECK(only_started(jobs, {0, 1, 2}));

    // Those three carry on, and the fourth waits for the last of them.
    play(client, ring, 0, true, 3);
    jobs[0].let_go();
    CHECK(only_started(jobs, {0, 1, 2}));
    jobs[1].let_go();
    CHECK(only_started(jobs, {0, 1, 2}));
    CHECK(jobs[2].worker().has_value());
    CHECK(exists(jobs[2].worker().value_or(0)));
    jobs[2].let_go();
    CHECK(only_started(jobs, {0, 1, 2, 3}));
    jobs[3].let_go();
    CHECK(outcomes(answers(client, ids.size()), ids) == all_read("job", ids.size()));
}

TEST_CASE("Library jobs: deck loads never wait", "[supervisor][library-jobs]") {
    // A long hang timeout: on macOS tsan, the engine's heartbeat has stood
    // still for over 500 ms while a third deck loaded, and the supervisor
    // killed it. Hang detection has its own tests; this one is about the
    // queue.
    const Session session{kFakeLibraryWorkerPath,
                          {"--library-workers", "2", "--hang-timeout", "10000"}};
    TrackClient library = join(session, "library");
    const std::vector<FakeJob> jobs = held_jobs(session.dir(), "job", 6);
    const std::vector<std::uint32_t> ids = send_reads(library, jobs);
    REQUIRE(only_started(jobs, {0, 1}));

    TrackClient decks = join(session, "decks");
    ClientRing ring = open_ring(decks);
    const fs::path track = write_silence(session.dir(), "long.wav");
    for (std::uint32_t deck = 0; deck < 4; ++deck) {
        const std::optional<ks::processes::test::Received> answer = load(decks, deck, track);
        // The log as it is after the load, not before.
        CAPTURE(deck, describe(answer), contents(session.kool_spin_log()));
        REQUIRE(file_loaded(answer).has_value());
        play(decks, ring, deck, true, deck + 1);
        CHECK(ks::track_loading::test::position_advances(*decks.decks, deck));
    }
    // The library's jobs are where they were.
    CHECK(started(jobs) == std::vector<std::size_t>{0, 1});
    for (const FakeJob& job : jobs) {
        job.let_go();
    }
    CHECK(outcomes(answers(library, ids.size()), ids) == all_read("job", ids.size()));
}

TEST_CASE("Library jobs: a worker that crashes", "[supervisor][library-jobs]") {
    SECTION("on its file, and before it, while a deck plays") {
        const Session session{kFakeLibraryWorkerPath};
        TrackClient client = join(session, "crashes");
        ClientRing ring = open_ring(client);
        REQUIRE(file_loaded(load(client, 0, write_silence(session.dir(), "long.wav"))).has_value());
        play(client, ring, 0, true, 1);

        const FakeJob crash = make_job(session.dir(), "crash", {.end = "crash"});
        const FakeJob early = make_job(session.dir(), "early", {.end = "crash-early"});
        const FakeJob good = make_job(session.dir(), "good", {.end = "read good"});
        const std::vector<std::uint32_t> ids = send_reads(client, {crash, early, good, good});
        const Answers all = answers(client, ids.size());
        CAPTURE(outcomes(all, ids), contents(session.kool_spin_log()));
        CHECK(outcome(all, ids[0]).starts_with("refused: "));
        CHECK(outcome(all, ids[0]).contains("signal 11"));
        CHECK(outcome(all, ids[1]).starts_with("unavailable: "));
        CHECK(outcome(all, ids[2]) == "read: good");
        CHECK(outcome(all, ids[3]) == "read: good");

        CHECK(ks::track_loading::test::keeps_beating(*client.decks));
        CHECK(ks::track_loading::test::position_advances(*client.decks, 0));
        CHECK(eventually([&] {
            return has_line(read_lines(session.kool_spin_log()),
                            {" warning library job 1 for client 'crashes' failed: ",
                             "ks-worker was killed by signal 11",
                             fs::canonical(crash.file).string()});
        }));
        CHECK(eventually([&] {
            return has_line(read_lines(session.kool_spin_log()),
                            {" warning library job 2 for client 'crashes' failed: ",
                             "ks-worker was killed by signal 9",
                             fs::canonical(early.file).string()});
        }));
    }

    SECTION("a ks-worker that can't run flags nothing") {
        const ks::ipc::test::TempDir dir;
        const fs::path broken = dir.path() / "broken-worker";
        ks::logs::test::write_file(broken, "#!/bin/sh\nexit 1\n");
        fs::permissions(broken, fs::perms::owner_all);
        const Session session{broken.string()};
        TrackClient client = join(session, "broken");
        const fs::path file = ks::read_job::test::fixture("tone.flac");
        constexpr std::size_t kJobs = 5;
        std::vector<std::uint32_t> ids;
        ids.reserve(kJobs);
        for (std::size_t i = 0; i < kJobs; ++i) {
            ids.push_back(send_read(client, file));
        }
        const Answers all = answers(client, ids.size());
        for (const std::uint32_t id : ids) {
            CHECK(outcome(all, id).starts_with("unavailable: "));
        }
    }
}

#ifdef __linux__
TEST_CASE("Library jobs: an answer just before the worker exits", "[supervisor][library-jobs]") {
    Session session{kFakeLibraryWorkerPath};
    TrackClient client = join(session, "late");
    const FakeJob job = held_jobs(session.dir(), "job", 1).front();
    const std::uint32_t id = send_read(client, job.file);
    REQUIRE(job.starts());
    const pid_t worker = job.worker().value_or(0);

    // kool_spin sees the answer and the exit at once.
    session.process().signal(SIGSTOP);
    REQUIRE(eventually([&] { return state_of(session.process().pid()) == 'T'; }));
    job.let_go();
    const bool exited = eventually([&] { return state_of(worker) == 'Z'; });
    session.process().signal(SIGCONT);
    REQUIRE(exited);
    CHECK(next_outcome(client, id) == "read: job0");
}
#endif

TEST_CASE("Library jobs: a worker that is told to stop", "[supervisor][library-jobs]") {
    const Session session{kFakeLibraryWorkerPath};
    TrackClient client = join(session, "stopped");
    const FakeJob job = held_jobs(session.dir(), "job", 1).front();
    const std::uint32_t id = send_read(client, job.file);
    REQUIRE(job.starts());

    // As the system does to every process when the user logs out. The worker
    // has answered the Ping by the time it takes the signal, and exits with
    // status 0.
    REQUIRE(::kill(job.worker().value_or(0), SIGTERM) == 0);
    CHECK(next_outcome(client, id).starts_with("unavailable: "));
    CHECK(gone(job.worker()));
}

TEST_CASE("Library jobs: a worker that sends nonsense", "[supervisor][library-jobs]") {
    const Session session{kFakeLibraryWorkerPath};
    TrackClient client = join(session, "nonsense");
    for (const std::string end : {"bad-frame", "bad-read"}) {
        CAPTURE(end);
        // It ignores SIGTERM, so it's gone only if it was killed.
        const FakeJob job =
            make_job(session.dir(), end, {.end = end, .held = false, .ignore_sigterm = true});
        CHECK(next_outcome(client, send_read(client, job.file)).starts_with("refused: "));
        CHECK(gone(job.worker()));
    }
    const FakeJob good = make_job(session.dir(), "good", {.end = "read good"});
    CHECK(next_outcome(client, send_read(client, good.file)) == "read: good");
}

TEST_CASE("Library jobs: a worker that hangs", "[supervisor][library-jobs]") {
    const Session session{kFakeLibraryWorkerPath,
                          {"--library-workers", "1", "--library-job-timeout", "3000"}};
    TrackClient client = join(session, "hangs");
    const FakeJob hung =
        make_job(session.dir(), "hung", {.end = "hang", .held = false, .ignore_sigterm = true});
    const FakeJob good = make_job(session.dir(), "good", {.end = "read good"});
    const std::vector<std::uint32_t> ids = send_reads(client, {hung, good});
    const Answers all = answers(client, ids.size());
    CAPTURE(contents(session.kool_spin_log()));
    CHECK(outcome(all, ids[0]).starts_with("refused: "));
    CHECK(outcome(all, ids[1]) == "read: good");
    CHECK(gone(hung.worker()));
}

TEST_CASE("Library jobs: time asleep doesn't count", "[supervisor][library-jobs]") {
    Session session{kFakeLibraryWorkerPath, {"--library-job-timeout", "5000"}};
    TrackClient client = join(session, "asleep");
    const FakeJob job = held_jobs(session.dir(), "job", 1).front();
    const std::uint32_t id = send_read(client, job.file);
    REQUIRE(job.starts());

    // Longer than the timeout. A sleep, because time is what's tested.
    session.process().signal(SIGSTOP);
    std::this_thread::sleep_for(Milliseconds{6'000});
    session.process().signal(SIGCONT);
    // It's awake, and has looked at the job, before the job goes on.
    REQUIRE(settled(client));
    job.let_go();
    CHECK(next_outcome(client, id) == "read: job0");
}

TEST_CASE("Library jobs: a client that leaves", "[supervisor][library-jobs]") {
    Session session{kFakeLibraryWorkerPath, {"--library-workers", "2"}};
    TrackClient stays = join(session, "stays");
    // The first worker opens ks-worker.log, which stays open: before the
    // baseline.
    const FakeJob first = make_job(session.dir(), "first", {.end = "read first"});
    REQUIRE(next_outcome(stays, send_read(stays, first.file)) == "read: first");
    const std::optional<std::size_t> before =
        ks::engine_restart::test::steady_descriptors(session.process().pid());

    const std::vector<FakeJob> jobs = held_jobs(session.dir(), "job", 7);
    {
        TrackClient leaves = join(session, "leaves");
        static_cast<void>(send_reads(leaves, jobs));
        REQUIRE(settled(leaves));
        REQUIRE(only_started(jobs, {0, 1}));
    }
    CHECK(gone(jobs[0].worker()));
    CHECK(gone(jobs[1].worker()));

    // The queue is first come, first served, so a later job that has been
    // read shows that none of the five is left in it.
    const FakeJob good = make_job(session.dir(), "good", {.end = "read good"});
    CHECK(next_outcome(stays, send_read(stays, good.file)) == "read: good");
    CHECK(started(jobs) == std::vector<std::size_t>{0, 1});
#ifdef __linux__
    REQUIRE(before.has_value());
    CHECK(eventually([&] {
        return ks::engine_restart::test::open_descriptors(session.process().pid()) == before;
    }));
#else
    static_cast<void>(before);
#endif
}

TEST_CASE("Library jobs: stopping", "[supervisor][library-jobs]") {
    Session session{kFakeLibraryWorkerPath, {"--library-workers", "2"}};
    TrackClient client = join(session, "stops");
    const FakeJob hung =
        make_job(session.dir(), "hung", {.end = "hang", .held = false, .ignore_sigterm = true});
    std::vector<FakeJob> jobs = held_jobs(session.dir(), "job", 4);
    jobs.insert(jobs.begin(), hung);
    const std::vector<std::uint32_t> ids = send_reads(client, jobs);
    REQUIRE(only_started(jobs, {0, 1}));

    const std::uint32_t stop = client.next_request++;
    const auto since = std::chrono::steady_clock::now();
    REQUIRE(ks::processes::test::send(client.connection,
                                      ks::ipc::Message{.request_id = stop, .body = msg::Stop{}}));
    // Every ReadFile's answer comes before Done.
    const Answers refused = answers(client, ids.size());
    for (const std::uint32_t id : ids) {
        CHECK(outcome(refused, id).starts_with("not supported: "));
    }
    const Answers done = answers(client, 1);
    REQUIRE(done.contains(stop));
    CHECK(std::holds_alternative<msg::Done>(done.at(stop).body));
    // Done comes only once every worker has ended.
    CHECK_FALSE(exists(jobs[0].worker().value_or(0)));
    CHECK_FALSE(exists(jobs[1].worker().value_or(0)));
    CHECK(session.process().wait(Milliseconds{3'000}) == 0);
    CHECK(std::chrono::steady_clock::now() - since < Milliseconds{3'000});
    CHECK(started(jobs) == std::vector<std::size_t>{0, 1});
}

TEST_CASE("Library jobs: an engine restart", "[supervisor][library-jobs]") {
    const Session session{kFakeLibraryWorkerPath, {"--library-workers", "1"}};
    TrackClient client = join(session, "restart");
    const std::vector<FakeJob> jobs = held_jobs(session.dir(), "job", 4);
    const std::vector<std::uint32_t> ids = send_reads(client, jobs);
    REQUIRE(only_started(jobs, {0}));
    const std::optional<pid_t> worker = jobs[0].worker();

    const auto engine = [&] {
        return ks::processes::test::lock_holder(session.dir(), ks::ipc::kEngineLockName)
            .value_or(0);
    };
    const pid_t old = engine();
    REQUIRE(old > 0);
    REQUIRE(::kill(old, SIGKILL) == 0);
    REQUIRE(eventually([&] { return engine() > 0 && engine() != old; }, Milliseconds{10'000}));
    // The running job is the one that was running.
    CHECK(exists(worker.value_or(0)));
    CHECK(jobs[0].worker() == worker);

    for (const FakeJob& job : jobs) {
        job.let_go();
    }
    CHECK(outcomes(answers(client, ids.size()), ids) == all_read("job", ids.size()));
}

TEST_CASE("Library jobs: successful jobs aren't logged", "[supervisor][library-jobs]") {
    const Session session{kWorkerPath, {"--library-workers", "4"}};
    TrackClient client = join(session, "quiet");
    const fs::path file = ks::read_job::test::fixture("tone.flac");
    constexpr std::size_t kJobs = 50;
    std::size_t sent = 0;
    while (sent < kJobs) {
        const std::size_t batch = std::min(kMaxClientLibraryJobs, kJobs - sent);
        std::vector<std::uint32_t> ids;
        ids.reserve(batch);
        for (std::size_t i = 0; i < batch; ++i) {
            ids.push_back(send_read(client, file));
        }
        const Answers all = answers(client, batch);
        for (const std::uint32_t id : ids) {
            REQUIRE(outcome(all, id).starts_with("read: "));
        }
        sent += batch;
    }

    CHECK(
        eventually([&] { return summary_of(read_lines(session.kool_spin_log())).read == kJobs; }));
    const std::vector<std::string> lines = read_lines(session.kool_spin_log());
    CAPTURE(lines);
    CHECK(summary_of(lines).read == kJobs);
    CHECK(summary_of(lines).refused == 0);
    CHECK(summary_of(lines).unavailable == 0);
    CHECK(has_line(lines, {" info library jobs: up to 4 at once"}));

    static const std::regex kOneJob{R"(library job \d)"};
    const auto about_one = [](const std::string& line) { return std::regex_search(line, kOneJob); };
    CHECK(std::ranges::none_of(lines, about_one));
    CHECK(std::ranges::none_of(read_lines(session.worker_log()), about_one));
}

TEST_CASE("Library jobs: usage", "[supervisor][library-jobs]") {
    const ks::ipc::test::TempDir dir;
    REQUIRE(!dir.path().empty());
    const fs::path err = dir.path() / "stderr";

    /// Runs kool_spin with `options` and a worker that doesn't exist, and
    /// returns its exit status: 1 if it takes the options, because it can't
    /// start.
    const auto run = [&](const std::vector<std::string>& options) {
        static_cast<void>(fs::remove(err));
        std::vector<std::string> args{
            "--runtime-dir", (dir.path() / "run").string(),
            "--log-dir",     (dir.path() / "logs").string(),
            "--engine",      std::string{ks::processes::test::kEnginePath},
            "--worker",      (dir.path() / "no-such-worker").string()};
        args.insert(args.end(), options.begin(), options.end());
        ks::processes::test::Process process = ks::processes::test::start(
            "/bin/sh", ks::logs::test::with_stderr(err, ks::processes::test::kKoolSpinPath, args));
        REQUIRE(process.pid() > 0);
        return process.wait(Milliseconds{10'000});
    };

    for (const auto& [option, most, too_many] :
         {std::array<std::string, 3>{"--library-workers", "16", "17"},
          std::array<std::string, 3>{"--library-job-timeout", "3600000", "3600001"}}) {
        for (const std::vector<std::string>& bad : std::vector<std::vector<std::string>>{
                 {option, "0"},
                 {option, too_many},
                 {option, "x"},
                 {option},
                 {option, "1", option, "1"},
             }) {
            CAPTURE(bad, contents(err));
            CHECK(run(bad) == 2);
            CHECK(std::ranges::any_of(read_lines(err), [](const std::string& line) {
                return line.starts_with("kool_spin: ");
            }));
        }
        for (const std::string& good : {std::string{"1"}, most}) {
            CAPTURE(option, good);
            CHECK(run({option, good}) == 1);
        }
    }
}
