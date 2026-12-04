// SPDX-License-Identifier: GPL-3.0-or-later
// The pieces of keeping the machine awake that the acceptance tests reach
// only through kool_spin (specs/health-checks/spec.md, step 10b): spawn()
// giving a child its standard input, output, and error, and
// --inhibit-command.
#include <ks/supervisor/options.h>
#include <ks/supervisor/spawn.h>

#include <catch2/catch_test_macros.hpp>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include <array>
#include <cerrno>
#include <expected>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace {

using ks::supervisor::Inherit;
using ks::supervisor::Options;
using ks::supervisor::parse_options;
using ks::supervisor::spawn;
using ks::supervisor::Stdio;

/// A pipe, closed when destroyed.
struct Pipe {
    std::array<int, 2> ends{-1, -1};
    Pipe() { REQUIRE(::pipe(ends.data()) == 0); }
    Pipe(const Pipe&) = delete;
    Pipe& operator=(const Pipe&) = delete;
    Pipe(Pipe&&) = delete;
    Pipe& operator=(Pipe&&) = delete;
    ~Pipe() {
        close_read();
        close_write();
    }
    [[nodiscard]] int read_end() const noexcept { return ends[0]; }
    [[nodiscard]] int write_end() const noexcept { return ends[1]; }
    void close_read() noexcept {
        if (ends[0] >= 0) {
            static_cast<void>(::close(ends[0]));
            ends[0] = -1;
        }
    }
    void close_write() noexcept {
        if (ends[1] >= 0) {
            static_cast<void>(::close(ends[1]));
            ends[1] = -1;
        }
    }
    /// Everything until every write end has closed.
    [[nodiscard]] std::string read_all() const {
        std::string text;
        std::array<char, 256> buffer{};
        for (;;) {
            const ssize_t got = ::read(ends[0], buffer.data(), buffer.size());
            if (got > 0) {
                text.append(buffer.data(), static_cast<std::size_t>(got));
            } else if (got == 0 || errno != EINTR) {
                return text;
            }
        }
    }
};

/// Waits for `pid`, and returns its exit status; -1 if it didn't exit.
int wait_for(pid_t pid) {
    int status = 0;
    pid_t reaped = ::waitpid(pid, &status, 0);
    while (reaped == -1 && errno == EINTR) {
        reaped = ::waitpid(pid, &status, 0);
    }
    return reaped == pid && WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

std::expected<Options, std::string> parse(const std::vector<std::string_view>& args) {
    return parse_options(args);
}

} // namespace

TEST_CASE("Spawn: standard input, output, and error", "[supervisor][spawn]") {
    Pipe in;
    Pipe out;
    Pipe err;
    const std::vector<std::string> args{
        "-c",
        R"sh(read line; echo "out $line"; echo "err $line" >&2; echo "group $(ps -o pgid= -p $$)")sh"};
    const std::expected<pid_t, std::error_code> pid =
        spawn("/bin/sh", args, {},
              Stdio{.in = in.read_end(), .out = out.write_end(), .err = err.write_end()});
    REQUIRE(pid.has_value());
    in.close_read();
    out.close_write();
    err.close_write();
    const std::string_view line = "hello\n";
    REQUIRE(::write(in.write_end(), line.data(), line.size()) == static_cast<ssize_t>(line.size()));
    in.close_write();

    const std::string said = out.read_all();
    CHECK(said.starts_with("out hello\n"));
    // It leads a process group of its own, as without stdio.
    CHECK(said.find("group") != std::string::npos);
    CHECK(said.find(std::to_string(*pid)) != std::string::npos);
    CHECK(err.read_all() == "err hello\n");
    CHECK(wait_for(*pid) == 0);
}

TEST_CASE("Spawn: stdio with other descriptors", "[supervisor][spawn]") {
    Pipe out;
    Pipe extra;
    const std::vector<std::string> args{"-c", R"(echo "three" >&3; echo "one")"};
    const std::array<Inherit, 1> fds{Inherit{.parent = extra.write_end(), .child = 3}};
    const std::expected<pid_t, std::error_code> pid =
        spawn("/bin/sh", args, fds, Stdio{.out = out.write_end()});
    REQUIRE(pid.has_value());
    out.close_write();
    extra.close_write();
    CHECK(out.read_all() == "one\n");
    CHECK(extra.read_all() == "three\n");
    CHECK(wait_for(*pid) == 0);
}

TEST_CASE("Spawn: a bad stdio descriptor is refused", "[supervisor][spawn]") {
    const std::vector<std::string> args{"-c", "true"};
    const std::expected<pid_t, std::error_code> pid = spawn("/bin/sh", args, {}, Stdio{.in = -2});
    REQUIRE_FALSE(pid.has_value());
    CHECK(pid.error() == std::make_error_code(std::errc::invalid_argument));
}

TEST_CASE("Options: --inhibit-command", "[supervisor][options]") {
    const std::expected<Options, std::string> given = parse({"--inhibit-command", "/bin/fake"});
    REQUIRE(given.has_value());
    CHECK(given->inhibit_command == std::filesystem::path{"/bin/fake"});
    CHECK_FALSE(parse({}).value().inhibit_command.has_value());

    for (const std::vector<std::string_view>& bad : std::vector<std::vector<std::string_view>>{
             {"--inhibit-command", "/a", "--inhibit-command", "/a"},
             {"--inhibit-command", "fake"},
             {"--inhibit-command", ""},
             {"--inhibit-command"}}) {
        const std::expected<Options, std::string> refused = parse(bad);
        REQUIRE_FALSE(refused.has_value());
        CHECK(refused.error().starts_with("kool_spin: "));
    }
    CHECK(ks::supervisor::usage().find("--inhibit-command") == std::string::npos);
}
