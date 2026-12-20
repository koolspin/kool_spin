// SPDX-License-Identifier: GPL-3.0-or-later
// The supervisor's signal handlers never interrupt real-time code. Its
// shared-memory calls and checksums are KS_NONBLOCKING, so under the rtsan
// preset a handler that interrupts one ends kool_spin. Other builds run this
// too, but can't fail that way.
#include <ks/ipc/runtime_dir.h>
#include <ks/supervisor/spawn.h>

#include <catch2/catch_test_macros.hpp>
#include <fcntl.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <expected>
#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

namespace {

namespace fs = std::filesystem;
using namespace std::chrono_literals;

/// A directory of the test's own, removed with everything in it.
class TempDir {
public:
    TempDir() {
        std::string name = (fs::temp_directory_path() / "ks-signals-XXXXXX").string();
        if (::mkdtemp(name.data()) != nullptr) {
            path_ = name;
        }
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
    TempDir(TempDir&&) = delete;
    TempDir& operator=(TempDir&&) = delete;
    ~TempDir() {
        if (!path_.empty()) {
            std::error_code ignored;
            fs::remove_all(path_, ignored);
        }
    }

    [[nodiscard]] const fs::path& path() const noexcept { return path_; }

private:
    fs::path path_;
};

/// A child process: reaped, after SIGKILL if it's still running, when this is
/// destroyed.
class Child {
public:
    explicit Child(pid_t pid) : pid_{pid} {}
    Child(const Child&) = delete;
    Child& operator=(const Child&) = delete;
    Child(Child&&) = delete;
    Child& operator=(Child&&) = delete;
    ~Child() {
        if (!ended()) {
            send(SIGKILL);
            static_cast<void>(status_within(10s));
        }
    }

    void send(int signal) const { static_cast<void>(::kill(pid_, signal)); }

    /// Whether it has ended. Its process ID stays its own until then.
    bool ended() {
        if (!status_) {
            int status = 0;
            if (::waitpid(pid_, &status, WNOHANG) == pid_) {
                status_ = status;
            }
        }
        return status_.has_value();
    }

    /// Its wait status, once it has ended; nothing if it doesn't in time.
    std::optional<int> status_within(std::chrono::milliseconds time) {
        const auto deadline = std::chrono::steady_clock::now() + time;
        while (!ended() && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(5ms);
        }
        return status_;
    }

private:
    pid_t pid_;
    std::optional<int> status_;
};

/// When destroyed, kills the engine that runs in a runtime directory, if there
/// is one: it plays on without kool_spin, so it outlives one that dies.
class EngineReaper {
public:
    explicit EngineReaper(fs::path dir) : dir_{std::move(dir)} {}
    EngineReaper(const EngineReaper&) = delete;
    EngineReaper& operator=(const EngineReaper&) = delete;
    EngineReaper(EngineReaper&&) = delete;
    EngineReaper& operator=(EngineReaper&&) = delete;
    ~EngineReaper() {
        const auto lock = ks::ipc::probe_lock(dir_, ks::ipc::kEngineLockName);
        if (lock && lock->held && lock->pid) {
            static_cast<void>(::kill(*lock->pid, SIGKILL));
        }
    }

private:
    fs::path dir_;
};

std::string contents(const fs::path& file) {
    const std::ifstream in{file};
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

} // namespace

TEST_CASE("Supervisor signals: none interrupts real-time code", "[supervisor][signals]") {
    const TempDir dir;
    REQUIRE(!dir.path().empty());
    const fs::path state = dir.path() / "state";
    REQUIRE(fs::create_directory(state));
    fs::permissions(state, fs::perms::owner_all);
    // A folder where the journal's temporary file goes: no write succeeds, so
    // the supervisor formats the journal, with its checksum, again every
    // interval, though nothing changes.
    REQUIRE(fs::create_directory(state / "session.journal.tmp"));

    const fs::path err = dir.path() / "stderr";
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg): open() is variadic
    const int err_fd = ::open(err.c_str(), O_WRONLY | O_CREAT | O_CLOEXEC, 0600);
    REQUIRE(err_fd >= 0);
    const std::vector<std::string> args{"--runtime-dir",
                                        dir.path() / "run",
                                        "--state-dir",
                                        state,
                                        "--log-dir",
                                        dir.path() / "logs",
                                        "--engine",
                                        KS_ENGINE_PATH,
                                        "--worker",
                                        KS_WORKER_PATH,
                                        "--journal-interval",
                                        "1",
                                        "--",
                                        "--backend",
                                        "null"};
    const std::expected<pid_t, std::error_code> pid = ks::supervisor::spawn(
        KS_KOOL_SPIN_PATH, args, {}, ks::supervisor::Stdio{.in = -1, .out = -1, .err = err_fd});
    ::close(err_fd);
    REQUIRE(pid.has_value());
    // Destroyed after kool_spin, which would restart an engine that's killed.
    const EngineReaper reaper{dir.path() / "run"};
    Child kool_spin{*pid};

    // Once it has said that it can't write the journal, it's trying again
    // every interval.
    const auto deadline = std::chrono::steady_clock::now() + 10s;
    while (!contents(err).contains("can't write the session journal") && !kool_spin.ended() &&
           std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(5ms);
    }
    CAPTURE(contents(err));
    REQUIRE(contents(err).contains("can't write the session journal"));

    // SIGCHLD is what a worker sends as it ends.
    for (int i = 0; i < 20'000 && !kool_spin.ended(); ++i) {
        kool_spin.send(SIGCHLD);
        std::this_thread::sleep_for(50us);
    }
    CAPTURE(contents(err));
    REQUIRE_FALSE(kool_spin.ended());

    // It still takes signals: it stops when it's asked to.
    kool_spin.send(SIGTERM);
    const std::optional<int> status = kool_spin.status_within(10s);
    CAPTURE(contents(err));
    CHECK(status == 0);
}
