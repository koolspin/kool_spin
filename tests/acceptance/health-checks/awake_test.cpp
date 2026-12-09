// SPDX-License-Identifier: GPL-3.0-or-later
// Acceptance tests for specs/health-checks/spec.md, step 10b: keeping the
// machine awake while a deck is loaded.
//
// kool_spin runs the inhibitor, `systemd-inhibit` (Linux) or `caffeinate`
// (macOS), around a `cat` reading a pipe the engine also holds. Most tests
// replace the tool with ks_fake_inhibitor, through the test-only
// `--inhibit-command`, which records each run (its arguments, process group,
// and the `cat` it starts) and can fail as polkit makes systemd-inhibit fail.
// "Awake: macOS assertions" runs the real `caffeinate`.
//
// The texts these tests look for in kool_spin.log, which the spec leaves to
// the implementation (requirement 25):
//
// - a warning containing "can't keep the machine awake", and for a tool that
//   exits, "status <n>" and the start of its standard error; for a tool that
//   can't be started, its path;
// - after a warning, an info line containing "keeping the machine awake
//   again".

#include <ks/ipc/frame.h>
#include <ks/ipc/messages.h>
#include <ks/ipc/state.h>

#include "health_support.h"
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <expected>
#include <filesystem>
#include <format>
#include <fstream>
#include <optional>
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#ifndef KS_FAKE_INHIBITOR_PATH
#error "KS_FAKE_INHIBITOR_PATH must name the ks_fake_inhibitor executable"
#endif

namespace {

using namespace ks::health_checks::test;
namespace ipc = ks::ipc;
namespace logs = ks::logs;
namespace processes = ks::processes;

/// How long the supervisor keeps the machine awake after the last deck is
/// unloaded (requirement 22).
constexpr Milliseconds kGrace{5'000};
/// How long it waits before trying a failed inhibitor again (requirement 25).
constexpr Milliseconds kRetry{30'000};

/// Requirement 23's arguments for this platform, after the tool's path.
std::vector<std::string> tool_args() {
#ifdef __APPLE__
    return {"-i", "-d", "cat"};
#else
    return {"--what=sleep:idle", "--who=kool_spin", "--why=A deck is loaded", "--mode=block",
            "cat"};
#endif
}

/// True if process `pid` has ended: it's gone, or (Linux) a zombie that its
/// new parent hasn't reaped yet.
bool gone(pid_t pid) {
    if (!processes::test::exists(pid)) {
        return true;
    }
#ifdef __linux__
    std::string stat;
    try {
        stat = play::slurp(std::filesystem::path{"/proc"} / std::to_string(pid) / "stat");
    } catch (const std::ios_base::failure&) {
        // Reaped between the check and the read: libstdc++ throws when read()
        // fails (ESRCH), whatever the stream's exception mask.
        return true;
    }
    const std::size_t name_end = stat.rfind(')');
    return stat.empty() || (name_end != std::string::npos && stat.size() > name_end + 2 &&
                            stat[name_end + 2] == 'Z');
#else
    return false;
#endif
}

/// True if no process is left in process group `group`.
bool group_gone(pid_t group) {
    return group > 0 && ::kill(-group, 0) == -1 && errno == ESRCH;
}

/// One run of the fake, as it recorded it.
struct Run {
    pid_t pid = 0;
    pid_t group = 0;
    pid_t parent = 0;
    /// The `cat` it started; 0 if it started none.
    pid_t child = 0;
    std::vector<std::string> args;
};

/// ks_fake_inhibitor, run through a script in a folder of its own, which
/// records its runs there. When destroyed, it kills every process group it
/// ran in, and every `cat` it started, that's still there.
class FakeInhibitor {
public:
    FakeInhibitor() { install(command()); }

    FakeInhibitor(const FakeInhibitor&) = delete;
    FakeInhibitor& operator=(const FakeInhibitor&) = delete;
    FakeInhibitor(FakeInhibitor&&) = delete;
    FakeInhibitor& operator=(FakeInhibitor&&) = delete;

    ~FakeInhibitor() {
        for (const Run& run : runs()) {
            if (run.group > 0 && run.group != ::getpgrp()) {
                ::kill(-run.group, SIGKILL);
            }
            if (run.child > 0) {
                ::kill(run.child, SIGKILL);
            }
        }
    }

    [[nodiscard]] const std::filesystem::path& dir() const noexcept { return dir_.path(); }

    /// The path to give `--inhibit-command`.
    [[nodiscard]] std::filesystem::path command() const { return dir_.path() / "inhibit"; }

    /// Writes the script that runs the fake, recording here, at `path`.
    void install(const std::filesystem::path& path) const {
        const std::filesystem::path temp = path.string() + ".tmp";
        {
            std::ofstream out{temp, std::ios::binary | std::ios::trunc};
            out << "#!/bin/sh\nexec '" << KS_FAKE_INHIBITOR_PATH << "' '" << dir_.path().string()
                << "' \"$@\"\n";
            REQUIRE(out.good());
        }
        REQUIRE(::chmod(temp.c_str(), 0755) == 0);
        std::filesystem::rename(temp, path);
    }

    /// From now on, each run writes "Access denied" to standard error and
    /// exits with status 1.
    void fail() const { touch("fail"); }

    /// From now on, each run's `cat` ignores SIGTERM.
    void stubborn() const { touch("stubborn"); }

    /// From now on, each run stays after its `cat` has ended, until a signal
    /// ends it.
    void linger() const { touch("linger"); }

    /// From now on, each run ignores SIGTERM itself (its `cat` doesn't).
    void deaf() const { touch("deaf"); }

    /// Every run so far, in order: only lines written whole.
    [[nodiscard]] std::vector<Run> runs() const {
        std::vector<Run> runs;
        const std::string text = play::slurp(dir_.path() / "runs");
        std::size_t start = 0;
        for (std::size_t end = text.find('\n'); end != std::string::npos;
             start = end + 1, end = text.find('\n', start)) {
            std::vector<std::string> fields;
            std::istringstream in{text.substr(start, end - start)};
            for (std::string field; std::getline(in, field, '\t');) {
                fields.push_back(std::move(field));
            }
            if (fields.size() < 4) {
                continue;
            }
            const std::span<const std::string> all{fields};
            runs.push_back(Run{.pid = std::stoi(all[0]),
                               .group = std::stoi(all[1]),
                               .parent = std::stoi(all[2]),
                               .child = std::stoi(all[3]),
                               .args = {all.begin() + 4, all.end()}});
        }
        return runs;
    }

    /// Waits up to `timeout` for `count` runs, and returns every run.
    [[nodiscard]] std::vector<Run> wait_for(std::size_t count, Milliseconds timeout) const {
        std::vector<Run> found;
        static_cast<void>(eventually(
            [&] {
                found = runs();
                return found.size() >= count;
            },
            timeout));
        return found;
    }

private:
    void touch(const char* name) const {
        const std::ofstream out{dir_.path() / name};
        REQUIRE(out.good());
    }

    ipc::test::TempDir dir_;
};

/// A session whose inhibitor is `command`.
HealthOptions inhibited_by(const std::filesystem::path& command) {
    HealthOptions options;
    options.supervisor = {"--inhibit-command", command.string()};
    return options;
}

/// A track's files' folder.
struct Files {
    ipc::test::TempDir dir;
    [[nodiscard]] std::filesystem::path track() const {
        return restart::write_sine(dir.path(), "ten.wav", 10);
    }
};

/// `ks-play load 0 <path>`, which returns once the engine has the track.
void load(const std::filesystem::path& dir, const std::filesystem::path& path) {
    const play::Finished loaded = play::run_play(dir, {"load", "0", path.string()});
    CAPTURE(loaded.out, loaded.err);
    REQUIRE(loaded.status == 0);
}

/// `ks-play unload 0`.
void unload(const std::filesystem::path& dir) {
    const play::Finished unloaded = play::run_play(dir, {"unload", "0"});
    CAPTURE(unloaded.out, unloaded.err);
    REQUIRE(unloaded.status == 0);
}

/// kool_spin.log, for the one session folder.
std::filesystem::path kool_spin_log(const HealthSession& session) {
    const std::vector<std::filesystem::path> folders = logs::test::session_folders(session.logs());
    return folders.size() == 1 ? folders.front() / "kool_spin.log" : std::filesystem::path{};
}

/// The lines of kool_spin.log at `level` that contain every one of `phrases`.
std::vector<std::string> log_lines(const HealthSession& session, std::string_view level,
                                   const std::vector<std::string>& phrases) {
    std::vector<std::string> found;
    for (const std::string& raw : logs::test::read_lines(kool_spin_log(session))) {
        const std::optional<logs::test::Line> line = logs::test::parse_line(raw);
        if (line && line->level == level &&
            std::ranges::all_of(phrases, [&](const std::string& phrase) {
                return line->text.find(phrase) != std::string::npos;
            })) {
            found.push_back(raw);
        }
    }
    return found;
}

/// Waits up to `timeout` for kool_spin.log to have a line at `level` with
/// every one of `phrases`, and returns how many it has.
std::size_t wait_for_lines(const HealthSession& session, std::string_view level,
                           const std::vector<std::string>& phrases,
                           Milliseconds timeout = Milliseconds{5'000} * kSlack) {
    std::size_t count = 0;
    static_cast<void>(eventually(
        [&] {
            count = log_lines(session, level, phrases).size();
            return count > 0;
        },
        timeout));
    return count;
}

/// Sleeps until `when`.
void sleep_until(Clock::time_point when) {
    std::this_thread::sleep_until(when);
}

/// The output and exit status of kool_spin run with `args`.
struct Ran {
    std::optional<int> status;
    std::string out;
};

Ran run_kool_spin(const std::filesystem::path& scratch, const std::vector<std::string>& args) {
    const std::filesystem::path out = scratch / "kool_spin.out";
    std::vector<std::string> shell{"-c", R"(exec "$@" </dev/null >"$0" 2>&1)", out.string(),
                                   std::string{processes::test::kKoolSpinPath}};
    shell.insert(shell.end(), args.begin(), args.end());
    Process process = processes::test::start("/bin/sh", shell);
    process.stop_with(SIGTERM);
    Ran ran;
    ran.status = process.wait(Milliseconds{10'000} * kSlack);
    ran.out = play::slurp(out);
    return ran;
}

#ifdef __APPLE__

/// What `command` writes to standard output.
std::string output_of(const std::string& command) {
    std::string out;
    // NOLINTNEXTLINE(cert-env33-c): the test runs fixed system tools
    FILE* const pipe = ::popen(command.c_str(), "r");
    if (pipe == nullptr) {
        return out;
    }
    std::array<char, 4096> buffer{};
    for (std::size_t got = 0; (got = std::fread(buffer.data(), 1, buffer.size(), pipe)) > 0;) {
        out.append(buffer.data(), got);
    }
    static_cast<void>(::pclose(pipe));
    return out;
}

/// One process, as ps lists it.
struct Listed {
    pid_t pid = 0;
    pid_t parent = 0;
    pid_t group = 0;
    /// Its command's path, or its name.
    std::string command;
};

/// Every process, from one ps listing.
std::vector<Listed> list_processes() {
    std::vector<Listed> listed;
    std::istringstream in{output_of("/bin/ps -A -o pid=,ppid=,pgid=,comm=")};
    for (std::string line; std::getline(in, line);) {
        std::istringstream fields{line};
        Listed process;
        if (!(fields >> process.pid >> process.parent >> process.group)) {
            continue;
        }
        std::getline(fields >> std::ws, process.command);
        listed.push_back(std::move(process));
    }
    return listed;
}

/// The caffeinate processes in a process group of its own that `supervisor`
/// started: the group's leader is its child, and the group isn't its own.
/// Given a command, caffeinate runs it in the process it was started as, and
/// holds its assertions in a child, in the same group.
std::vector<Listed> caffeinates_under(const std::vector<Listed>& listed, pid_t supervisor) {
    const auto find = [&](pid_t pid) {
        return std::ranges::find_if(listed, [&](const Listed& p) { return p.pid == pid; });
    };
    const auto own = find(supervisor);
    std::vector<Listed> found;
    for (const Listed& process : listed) {
        if (std::filesystem::path{process.command}.filename() != "caffeinate") {
            continue;
        }
        const auto leader = find(process.group);
        if (leader != listed.end() && leader->parent == supervisor &&
            (own == listed.end() || own->group != process.group)) {
            found.push_back(process);
        }
    }
    return found;
}

/// The assertions `pmset -g assertions` lists for processes in group `group`,
/// by `listed`.
std::set<std::string> assertions_in_group(const std::string& assertions,
                                          const std::vector<Listed>& listed, pid_t group) {
    static const std::regex kLine{R"(pid (\d+)\([^)]*\): .*?(PreventUser\w+))"};
    std::set<std::string> found;
    std::istringstream in{assertions};
    for (std::string line; std::getline(in, line);) {
        std::smatch match;
        if (std::regex_search(line, match, kLine)) {
            const pid_t pid = std::stoi(match[1].str());
            if (std::ranges::any_of(
                    listed, [&](const Listed& p) { return p.pid == pid && p.group == group; })) {
                found.insert(match[2].str());
            }
        }
    }
    return found;
}

/// Every process in `listed` in group `group`, one per line, for messages.
std::string describe_group(const std::vector<Listed>& listed, pid_t group) {
    std::string text;
    for (const Listed& p : listed) {
        if (p.group == group) {
            text += std::format("{} parent {} group {} {}\n", p.pid, p.parent, p.group, p.command);
        }
    }
    return text;
}

#endif // __APPLE__

} // namespace

TEST_CASE("Awake: while a deck is loaded", "[awake][process]") {
    // Once with a cat that ignores SIGTERM, which only the supervisor's
    // SIGKILL to what's left of the group ends.
    const bool stubborn = GENERATE(false, true);
    CAPTURE(stubborn);
    const Files files;
    const std::filesystem::path track = files.track();
    const FakeInhibitor fake;
    if (stubborn) {
        fake.stubborn();
    }
    HealthSession session{inhibited_by(fake.command())};
    CAPTURE(session.stderr_text());

    // With no deck loaded, the engine is told the machine may sleep, which
    // isn't a failure, and nothing runs.
    const HealthRun idle =
        health_until(session.dir(), [](const HealthRun& run) { return run.get("awake"); });
    CHECK(idle.get("awake") == "not-blocked");
    CHECK_FALSE(idle.fails("awake"));
    std::this_thread::sleep_for(Milliseconds{1'000});
    CHECK(fake.runs().empty());

    // Within 1 s of a load, the inhibitor runs, with exactly the tool's
    // arguments, in a process group of its own, started by kool_spin.
    load(session.dir(), track);
    const std::vector<Run> started = fake.wait_for(1, Milliseconds{1'000} * kSlack);
    CAPTURE(play::slurp(kool_spin_log(session)));
    REQUIRE(started.size() == 1);
    const Run& run = started.front();
    CHECK(run.args == tool_args());
    CHECK(run.group == run.pid);
    CHECK(run.parent == session.process().pid());
    CHECK(run.group != ::getpgid(session.process().pid()));
    REQUIRE(run.child > 0);
    CHECK_FALSE(gone(run.child));

    const HealthRun blocked =
        health_until(session.dir(), [](const HealthRun& r) { return r.get("awake") == "blocked"; });
    CHECK(blocked.get("awake") == "blocked");
    CHECK_FALSE(blocked.fails("awake"));

    // An unload and a load 1 s apart: the same process keeps running, past
    // the grace that the unload started.
    unload(session.dir());
    const Clock::time_point swapped = Clock::now();
    std::this_thread::sleep_for(Milliseconds{1'000});
    load(session.dir(), track);
    sleep_until(swapped + kGrace + Milliseconds{1'000});
    CHECK(fake.runs().size() == 1);
    CHECK_FALSE(gone(run.pid));
    CHECK_FALSE(gone(run.child));

    // 5 s after the unload, its process group is gone, and not before.
    unload(session.dir());
    const Clock::time_point unloaded = Clock::now();
    sleep_until(unloaded + kGrace - Milliseconds{1'000});
    CHECK_FALSE(group_gone(run.group));
    CHECK(eventually([&] { return group_gone(run.group); },
                     Milliseconds{1'000} + Milliseconds{2'000} * kSlack));
    CHECK(gone(run.child));
    CHECK(fake.runs().size() == 1);

    const HealthRun after = health_until(
        session.dir(), [](const HealthRun& r) { return r.get("awake") == "not-blocked"; });
    CHECK(after.get("awake") == "not-blocked");
    CHECK_FALSE(after.fails("awake"));
}

TEST_CASE("Awake: an engine restart keeps it", "[awake][process]") {
    const Files files;
    const FakeInhibitor fake;
    HealthSession session{inhibited_by(fake.command())};
    CAPTURE(session.stderr_text());
    const std::expected<HealthView, std::string> view = HealthView::open(session.dir());
    REQUIRE(view.has_value());

    load_and_play(session.dir(), files.track());
    const std::vector<Run> started = fake.wait_for(1, Milliseconds{1'000} * kSlack);
    REQUIRE(started.size() == 1);
    const Run& run = started.front();
    // Enough passes that the new engine's count starts below the old one's.
    REQUIRE(eventually([&] { return view->passes() >= 3; }, Milliseconds{5'000} * kSlack));

    const pid_t old_engine = session.engine();
    REQUIRE(old_engine > 0);
    REQUIRE(::kill(old_engine, SIGKILL) == 0);
    const std::uint64_t old_passes = view->passes();

    // The new engine is told, after its Ready, that the machine is kept
    // awake, by the same inhibitor, which never stopped.
    CHECK(eventually(
        [&] {
            const pid_t engine = session.engine();
            const std::optional<ks::ipc::HealthState> health = view->health();
            return engine > 0 && engine != old_engine && health && health->passes >= 1 &&
                   health->passes < old_passes && health->awake == ks::ipc::kAwakeBlocked;
        },
        Milliseconds{10'000} * kSlack));
    CAPTURE(play::slurp(kool_spin_log(session)));
    CHECK(fake.runs().size() == 1);
    CHECK_FALSE(gone(run.pid));
    CHECK_FALSE(gone(run.child));
}

TEST_CASE("Awake: a supervisor crash keeps it", "[awake][process]") {
    const Files files;
    const FakeInhibitor fake;
    HealthSession session{inhibited_by(fake.command())};
    CAPTURE(session.stderr_text());
    std::expected<ks::ipc::Connection, std::error_code> connection =
        processes::test::connect(session.dir());
    REQUIRE(connection.has_value());
    const std::expected<processes::test::StateView, std::string> state =
        processes::test::hello(*connection, "awake test");
    REQUIRE(state.has_value());

    load_and_play(session.dir(), files.track());
    const std::vector<Run> started = fake.wait_for(1, Milliseconds{1'000} * kSlack);
    REQUIRE(started.size() == 1);
    const Run& run = started.front();
    REQUIRE(run.child > 0);
    const pid_t engine = session.engine();
    REQUIRE(engine > 0);

    session.process().signal(SIGKILL);
    REQUIRE(session.process().wait() == 128 + SIGKILL);

    // The engine plays on, and so does the fake's cat.
    CHECK(processes::test::heartbeat_keeps_increasing(*state, Milliseconds{2'000}));
    CHECK_FALSE(gone(run.child));
    CHECK_FALSE(gone(run.pid));

    // Once the engine has gone, so has everything the fake ran.
    REQUIRE(::kill(engine, SIGTERM) == 0);
    CHECK(eventually([&] { return gone(run.child); }, Milliseconds{1'000} * kSlack));
    CHECK(eventually([&] { return group_gone(run.group); }, Milliseconds{2'000} * kSlack));
}

TEST_CASE("Awake: an inhibitor that fails", "[awake][process]") {
    const Files files;
    const FakeInhibitor fake;
    const std::vector<std::string> warned{"can't keep the machine awake"};

    // The first try comes after `loading`, and the warning before `warned_at`,
    // so the retry, 30 s after the first try, comes after loading + 30 s,
    // and by warned_at + 30 s.
    SECTION("it exits with status 1") {
        fake.fail();
        const HealthSession session{inhibited_by(fake.command())};
        CAPTURE(session.stderr_text());
        const Clock::time_point loading = Clock::now();
        load_and_play(session.dir(), files.track());
        REQUIRE(fake.wait_for(1, Milliseconds{1'000} * kSlack).size() == 1);

        CHECK(wait_for_lines(session, "warning", {warned.front(), "status 1", "Access denied"}) ==
              1);
        const Clock::time_point warned_at = Clock::now();
        CAPTURE(play::slurp(kool_spin_log(session)));
        const HealthRun health = health_until(session.dir(), [](const HealthRun& r) {
            return r.get("awake") == "not-blocked" && r.fails("awake");
        });
        CHECK(health.get("awake") == "not-blocked");
        CHECK(health.fails("awake"));
        CHECK(deck0_plays(session.dir()));

        // Tried again 30 s later, and not before; still one warning.
        sleep_until(loading + kRetry - Milliseconds{1'000});
        CHECK(fake.runs().size() == 1);
        CHECK(
            fake.wait_for(2, std::chrono::duration_cast<Milliseconds>(
                                 warned_at + kRetry + Milliseconds{3'000} * kSlack - Clock::now()))
                .size() == 2);
        std::this_thread::sleep_for(Milliseconds{1'000});
        CHECK(log_lines(session, "warning", warned).size() == 1);
    }

    SECTION("it doesn't exist") {
        const std::filesystem::path missing = fake.dir() / "missing";
        const HealthSession session{inhibited_by(missing)};
        CAPTURE(session.stderr_text());
        const Clock::time_point loading = Clock::now();
        load_and_play(session.dir(), files.track());

        CHECK(wait_for_lines(session, "warning", {warned.front(), missing.string()}) == 1);
        const Clock::time_point warned_at = Clock::now();
        CAPTURE(play::slurp(kool_spin_log(session)));
        const HealthRun health = health_until(session.dir(), [](const HealthRun& r) {
            return r.get("awake") == "not-blocked" && r.fails("awake");
        });
        CHECK(health.get("awake") == "not-blocked");
        CHECK(health.fails("awake"));
        CHECK(deck0_plays(session.dir()));

        // Once it exists, the next try, 30 s after the first, runs it, and
        // logs one info line; and not before.
        fake.install(missing);
        sleep_until(loading + kRetry - Milliseconds{1'000});
        CHECK(fake.runs().empty());
        CHECK(
            fake.wait_for(1, std::chrono::duration_cast<Milliseconds>(
                                 warned_at + kRetry + Milliseconds{3'000} * kSlack - Clock::now()))
                .size() == 1);
        CHECK(wait_for_lines(session, "info", {"keeping the machine awake again"}) == 1);
        const HealthRun recovered = health_until(
            session.dir(), [](const HealthRun& r) { return r.get("awake") == "blocked"; });
        CHECK(recovered.get("awake") == "blocked");
        CHECK_FALSE(recovered.fails("awake"));
        CHECK(log_lines(session, "warning", warned).size() == 1);
    }
}

TEST_CASE("Awake: stopping", "[awake][process]") {
    const Files files;
    // Once with a fake that ignores SIGTERM too, which only the SIGKILL that
    // kool_spin sends 1 s later ends.
    const bool deaf = GENERATE(false, true);
    CAPTURE(deaf);
    const FakeInhibitor fake;
    // The fake doesn't exit when its cat sees the engine's end of the pipe
    // close: only kool_spin's signal ends it.
    fake.linger();
    if (deaf) {
        fake.deaf();
    }
    HealthSession session{inhibited_by(fake.command())};
    CAPTURE(session.stderr_text());
    load_and_play(session.dir(), files.track());
    const std::vector<Run> started = fake.wait_for(1, Milliseconds{1'000} * kSlack);
    REQUIRE(started.size() == 1);
    const Run& run = started.front();

    session.process().signal(SIGTERM);
    REQUIRE(session.process().wait(Milliseconds{10'000} * kSlack) == 0);
    // kool_spin reaped the fake before it exited; its cat, signalled with it,
    // may take a moment longer.
    CHECK(gone(run.pid));
    CHECK(eventually([&] { return group_gone(run.group); }, Milliseconds{1'000} * kSlack));
    CHECK(eventually([&] { return gone(run.child); }, Milliseconds{1'000} * kSlack));
}

TEST_CASE("Awake: macOS assertions", "[awake][process]") {
#ifndef __APPLE__
    SKIP("caffeinate and pmset are macOS only");
#else
    const Files files;
    HealthSession session;
    CAPTURE(session.stderr_text());
    load(session.dir(), files.track());

    const std::set<std::string> both{"PreventUserIdleDisplaySleep", "PreventUserIdleSystemSleep"};
    const pid_t supervisor = session.process().pid();
    std::vector<Listed> listed;
    std::vector<Listed> caffeinates;
    std::string assertions;
    std::set<std::string> held;
    CHECK(eventually(
        [&] {
            listed = list_processes();
            assertions = output_of("/usr/bin/pmset -g assertions");
            caffeinates = caffeinates_under(listed, supervisor);
            if (caffeinates.size() != 1) {
                return false;
            }
            held = assertions_in_group(assertions, listed, caffeinates.front().group);
            return std::ranges::includes(held, both);
        },
        Milliseconds{5'000} * kSlack));
    // What was looked at last, if that fails.
    const auto own =
        std::ranges::find_if(listed, [&](const Listed& p) { return p.pid == supervisor; });
    std::set<pid_t> groups;
    for (const Listed& p : listed) {
        if (p.parent == supervisor) {
            groups.insert(p.group);
        }
    }
    std::string children;
    for (const pid_t g : groups) {
        children += describe_group(listed, g);
    }
    CAPTURE(held, children, assertions, play::slurp(kool_spin_log(session)));
    REQUIRE(caffeinates.size() == 1);
    // In a process group of its own, which kool_spin started (caffeinates_under
    // checks that its leader is kool_spin's child).
    const pid_t group = caffeinates.front().group;
    REQUIRE(own != listed.end());
    CHECK(group != own->group);
    CHECK(std::ranges::includes(held, both));

    unload(session.dir());
    CHECK(eventually(
        [&] {
            held = assertions_in_group(output_of("/usr/bin/pmset -g assertions"), list_processes(),
                                       group);
            return std::ranges::none_of(
                both, [&](const std::string& name) { return held.contains(name); });
        },
        kGrace + Milliseconds{3'000} * kSlack));
#endif
}

TEST_CASE("Awake: the KeepAwake message", "[awake][messages]") {
    using ks::ipc::decode;
    using ks::ipc::encode;
    using ks::ipc::Frame;
    using ks::ipc::Message;
    using ks::ipc::MessageError;
    using ks::ipc::MessageType;
    using ks::ipc::msg::KeepAwake;
    using ks::ipc::msg::KeepAwakeState;

    const auto frame = [](std::uint32_t request_id, std::vector<std::byte> body,
                          std::uint8_t descriptors = 0) {
        return Frame{.type = 29,
                     .request_id = request_id,
                     .descriptor_count = descriptors,
                     .body = std::move(body)};
    };

    CHECK(static_cast<int>(MessageType::KeepAwake) == 29);

    SECTION("both states round trip") {
        for (const auto& [state, byte] : {std::pair{KeepAwakeState::Blocked, std::byte{1}},
                                          std::pair{KeepAwakeState::NotBlocked, std::byte{2}}}) {
            const Message message{.request_id = 0, .body = KeepAwake{.state = state}};
            CHECK(encode(message) == frame(0, {byte}));
            CHECK(decode(frame(0, {byte})) == message);
        }
    }

    SECTION("refusals") {
        CHECK(decode(frame(0, {std::byte{0}})) == std::unexpected{MessageError::BadField});
        CHECK(decode(frame(0, {std::byte{3}})) == std::unexpected{MessageError::BadField});
        CHECK(decode(frame(1, {std::byte{1}})) == std::unexpected{MessageError::WrongRequestId});
        CHECK(decode(frame(0, {})) == std::unexpected{MessageError::ShortBody});
        CHECK(decode(frame(0, {std::byte{1}, std::byte{0}})) ==
              std::unexpected{MessageError::LongBody});
        CHECK(decode(frame(0, {std::byte{1}}, 1)) == std::unexpected{MessageError::WrongFdCount});

        CHECK(encode(Message{
                  .request_id = 0,
                  .body = KeepAwake{.state = std::bit_cast<KeepAwakeState>(std::uint8_t{0})}}) ==
              std::unexpected{MessageError::BadField});
        CHECK(encode(Message{
                  .request_id = 0,
                  .body = KeepAwake{.state = std::bit_cast<KeepAwakeState>(std::uint8_t{3})}}) ==
              std::unexpected{MessageError::BadField});
        CHECK(
            encode(Message{.request_id = 1, .body = KeepAwake{.state = KeepAwakeState::Blocked}}) ==
            std::unexpected{MessageError::WrongRequestId});
    }

    SECTION("an unknown type") {
        // Never a MessageType: later steps take the numbers after the last
        // type, starting with specs/read-job/spec.md's 30.
        CHECK(decode(Frame{.type = 65'535, .request_id = 1, .descriptor_count = 0, .body = {}}) ==
              std::unexpected{MessageError::UnknownType});
    }
}

TEST_CASE("Awake: options", "[awake][options]") {
    const ipc::test::TempDir dir;
    const FakeInhibitor fake;
    const auto run = [&](std::vector<std::string> options) {
        options.insert(options.begin(), {"--runtime-dir", dir.path().string()});
        return run_kool_spin(dir.path(), options);
    };
    for (const std::vector<std::string>& bad :
         std::vector<std::vector<std::string>>{{"--inhibit-command", fake.command().string(),
                                                "--inhibit-command", fake.command().string()},
                                               {"--inhibit-command", "inhibit"},
                                               {"--inhibit-command", ""},
                                               {"--inhibit-command"}}) {
        const Ran said = run(bad);
        CAPTURE(bad, said.out);
        CHECK(said.status == 2);
        CHECK(said.out.find("kool_spin: ") != std::string::npos);
    }
    const Ran help = run({"--help"});
    CAPTURE(help.out);
    CHECK(help.status == 0);
    CHECK(help.out.find("--inhibit-command") == std::string::npos);
    CHECK(fake.runs().empty());
}
