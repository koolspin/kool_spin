// SPDX-License-Identifier: GPL-3.0-or-later
// For the keep-awake tests (specs/health-checks/spec.md, step 10b): stands in
// for systemd-inhibit or caffeinate, through `kool_spin --inhibit-command`.
//
//   ks_fake_inhibitor <dir> [tool options...] <command> [args...]
//
// The test runs it through a script that passes <dir>, the test's own folder,
// before the arguments kool_spin gives. Each run appends one line to
// <dir>/runs, in a single write:
//
//   <pid> TAB <process group> TAB <parent> TAB <child> [TAB <argument>]...
//
// with every argument kool_spin gave, and <child> the command's process ID (0
// if none was started). Then:
//
// - if <dir>/fail exists, it writes "Access denied" to standard error and
//   exits with status 1, as systemd-inhibit does when polkit refuses;
// - otherwise it runs the command, the first argument that doesn't start with
//   '-', as a child, with its own standard input, and exits as the child
//   does. Like the real tools, it holds its "block" while the command runs.
//
// Three more files change how it runs:
//
// - <dir>/stubborn: the command runs with SIGTERM ignored, so that only
//   SIGKILL ends it (an ignored signal stays ignored across exec);
// - <dir>/linger: once the command has ended, the fake stays until a signal
//   ends it, rather than exiting as the real tools do;
// - <dir>/deaf: the fake itself ignores SIGTERM, so that only SIGKILL ends
//   it (its command doesn't, unless <dir>/stubborn exists too).

#include <fcntl.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

/// Appends `line` to `file` in one write.
void append(const std::filesystem::path& file, const std::string& line) {
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg): open() is variadic
    const int fd = ::open(file.c_str(), O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
    if (fd < 0) {
        std::perror("ks_fake_inhibitor: open");
        std::_Exit(126);
    }
    const ssize_t written = ::write(fd, line.data(), line.size());
    static_cast<void>(::close(fd));
    if (std::cmp_not_equal(written, line.size())) {
        std::perror("ks_fake_inhibitor: write");
        std::_Exit(126);
    }
}

/// Records this run, with `child` and `args`.
void record(const std::filesystem::path& dir, pid_t child, std::span<const std::string> args) {
    std::string line = std::to_string(::getpid()) + '\t' + std::to_string(::getpgrp()) + '\t' +
                       std::to_string(::getppid()) + '\t' + std::to_string(child);
    for (const std::string& arg : args) {
        line += '\t';
        line += arg;
    }
    line += '\n';
    append(dir / "runs", line);
}

} // namespace

int main(int argc, char** argv) {
    const std::span<char*> all{argv, static_cast<std::size_t>(argc)};
    if (all.size() < 2) {
        std::fputs("usage: ks_fake_inhibitor <dir> [args...]\n", stderr);
        return 64;
    }
    const std::filesystem::path dir{all[1]};
    const std::vector<std::string> args{all.begin() + 2, all.end()};

    if (std::filesystem::exists(dir / "fail")) {
        record(dir, 0, args);
        std::fputs("Access denied\n", stderr);
        return 1;
    }

    const auto command =
        std::ranges::find_if(args, [](const std::string& arg) { return !arg.starts_with('-'); });
    if (command == args.end()) {
        record(dir, 0, args);
        std::fputs("ks_fake_inhibitor: no command\n", stderr);
        return 64;
    }
    std::vector<std::string> command_args{command, args.end()};
    std::vector<char*> command_argv;
    command_argv.reserve(command_args.size() + 1);
    for (std::string& arg : command_args) {
        command_argv.push_back(arg.data());
    }
    command_argv.push_back(nullptr);

    const bool stubborn = std::filesystem::exists(dir / "stubborn");
    const bool linger = std::filesystem::exists(dir / "linger");
    // Ignored before the fork, so that no SIGTERM can come in between.
    if (std::filesystem::exists(dir / "deaf")) {
        static_cast<void>(std::signal(SIGTERM, SIG_IGN));
    }
    const pid_t child = ::fork();
    if (child < 0) {
        std::perror("ks_fake_inhibitor: fork");
        return 126;
    }
    if (child == 0) {
        static_cast<void>(std::signal(SIGTERM, stubborn ? SIG_IGN : SIG_DFL));
        ::execvp(command_argv.front(), command_argv.data());
        std::_Exit(127);
    }
    record(dir, child, args);

    int status = 0;
    pid_t result = ::waitpid(child, &status, 0);
    while (result == -1 && errno == EINTR) {
        result = ::waitpid(child, &status, 0);
    }
    if (result != child) {
        return 126;
    }
    if (linger) {
        for (;;) {
            ::pause();
        }
    }
    if (WIFEXITED(status)) {
        return WEXITSTATUS(status);
    }
    return 128 + (WIFSIGNALED(status) ? WTERMSIG(status) : 0);
}
