// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Helpers for the acceptance tests of specs/library-core/spec.md: temporary
// folders, running ks-library and the helper program, and reading a database
// directly with SQLiteCpp.

#include <ks/library/database.h>
#include <ks/supervisor/spawn.h>

#include <SQLiteCpp/SQLiteCpp.h>
#include <catch2/catch_test_macros.hpp>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <ctime>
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
#include <vector>

namespace ks::library_core::test {

namespace fs = std::filesystem;
using namespace std::chrono_literals;

inline constexpr std::string_view kLibraryPath = KS_LIBRARY_PATH;
inline constexpr std::string_view kHelperPath = KS_LIBRARY_HELPER_PATH;

/// 2026-12-06 15:30:00 UTC, which the tests set the clock to.
inline constexpr std::chrono::sys_seconds kT0{1'796'571'000s};

inline std::chrono::system_clock::time_point at(std::chrono::sys_seconds time) {
    return std::chrono::system_clock::time_point{time};
}

/// A private temporary directory (mode 0700), removed with everything in it
/// when destroyed. Each test gets its own, so tests can run in parallel. Its
/// path is canonical, so that it compares equal to the paths ks-library
/// stores (on macOS, /tmp and /var are links into /private).
class TempDir {
public:
    TempDir() {
        std::string pattern = (fs::temp_directory_path() / "ks-library-XXXXXX").string();
        if (::mkdtemp(pattern.data()) != nullptr) {
            path_ = fs::canonical(pattern);
        }
        REQUIRE(!path_.empty());
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
    TempDir(TempDir&&) = delete;
    TempDir& operator=(TempDir&&) = delete;

    ~TempDir() {
        if (!path_.empty()) {
            // Folders a test made unwritable or unreadable can't be emptied.
            std::error_code ignored;
            for (auto it =
                     fs::recursive_directory_iterator{
                         path_, fs::directory_options::skip_permission_denied, ignored};
                 it != fs::recursive_directory_iterator{}; it.increment(ignored)) {
                if (it->is_directory(ignored) && !it->is_symlink(ignored)) {
                    fs::permissions(it->path(), fs::perms::owner_all, fs::perm_options::add,
                                    ignored);
                }
            }
            fs::remove_all(path_, ignored);
        }
    }

    [[nodiscard]] const fs::path& path() const noexcept { return path_; }

private:
    fs::path path_;
};

/// Permissions don't stop root.
inline void skip_as_root() {
    if (::geteuid() == 0) {
        SKIP("root ignores permissions");
    }
}

/// Creates the folder `path`, and any missing parents, with mode 0700.
inline void make_folder(const fs::path& path) {
    fs::create_directories(path);
    fs::permissions(path, fs::perms::owner_all);
}

/// A file's bytes, or nothing if it can't be read.
inline std::optional<std::string> bytes_of(const fs::path& path) {
    std::ifstream in{path, std::ios::binary};
    if (!in) {
        return std::nullopt;
    }
    return std::string{std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}};
}

inline void write_file(const fs::path& path, std::string_view text) {
    std::ofstream out{path, std::ios::binary};
    out << text;
    REQUIRE(out.good());
}

/// The lines of `text`, without their newlines.
inline std::vector<std::string> lines_of(const std::string& text) {
    std::vector<std::string> lines;
    std::string::size_type start = 0;
    while (start < text.size()) {
        const std::string::size_type end = text.find('\n', start);
        if (end == std::string::npos) {
            lines.push_back(text.substr(start));
            break;
        }
        lines.push_back(text.substr(start, end - start));
        start = end + 1;
    }
    return lines;
}

/// The permission bits of `path`.
inline unsigned mode_of(const fs::path& path) {
    struct stat status{};
    REQUIRE(::lstat(path.c_str(), &status) == 0);
    return static_cast<unsigned>(status.st_mode) & 07777U;
}

/// How a program is run: its working directory, and changes to its
/// environment: `{"NAME", "value"}` sets one, and `{"NAME", nothing}` removes
/// it.
struct RunOptions {
    fs::path cwd = "/";
    std::vector<std::pair<std::string, std::optional<std::string>>> env;
};

/// A program running with standard input from /dev/null, and standard
/// output and standard error each in a file. Killed with SIGKILL when
/// destroyed, if it's still running.
class Process {
public:
    Process(const fs::path& scratch, std::string_view program, const std::vector<std::string>& args,
            const RunOptions& options = {}) {
        static int counter = 0;
        const std::string stem =
            "process-" + std::to_string(::getpid()) + "-" + std::to_string(counter++);
        out_ = scratch / (stem + ".out");
        err_ = scratch / (stem + ".err");
        // The script: `cd` to $3, then exec env's arguments, the program, and
        // its arguments, with output to $1 and $2.
        const std::string script = std::string{R"(out=$1 err=$2 dir=$3; shift 3; )"} +
                                   R"(cd -- "$dir" || exit 125; )" +
                                   R"(exec /usr/bin/env "$@" </dev/null >"$out" 2>"$err")";
        std::vector<std::string> shell{"-c",          script,        "sh",
                                       out_.string(), err_.string(), options.cwd.string()};
        // env takes its options before any assignment.
        for (const auto& [name, value] : options.env) {
            if (!value) {
                shell.emplace_back("-u");
                shell.push_back(name);
            }
        }
        for (const auto& [name, value] : options.env) {
            if (value) {
                shell.push_back(name + "=" + *value);
            }
        }
        shell.emplace_back(program);
        shell.insert(shell.end(), args.begin(), args.end());
        const std::expected<pid_t, std::error_code> pid = supervisor::spawn("/bin/sh", shell, {});
        REQUIRE(pid.has_value());
        pid_ = *pid;
    }
    Process(const Process&) = delete;
    Process& operator=(const Process&) = delete;
    Process(Process&&) = delete;
    Process& operator=(Process&&) = delete;
    ~Process() { kill(); }

    [[nodiscard]] pid_t pid() const noexcept { return pid_; }

    /// Waits up to `timeout` for it to end. Its exit status, or 128 plus the
    /// signal that ended it; nothing if it's still running.
    std::optional<int> wait(std::chrono::milliseconds timeout = 60s) {
        if (status_) {
            return status_;
        }
        const auto deadline = std::chrono::steady_clock::now() + timeout;
        for (;;) {
            int status = 0;
            const pid_t result = ::waitpid(pid_, &status, WNOHANG);
            if (result == pid_) {
                status_ = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
                return status_;
            }
            if (result == -1 && errno != EINTR) {
                return std::nullopt;
            }
            if (std::chrono::steady_clock::now() >= deadline) {
                return std::nullopt;
            }
            std::this_thread::sleep_for(2ms);
        }
    }

    /// Sends `signal`, if it's still running.
    void signal(int signal) const {
        if (!status_) {
            static_cast<void>(::kill(pid_, signal));
        }
    }

    /// Kills it with SIGKILL, and waits for it. Its status, as wait().
    std::optional<int> kill() {
        signal(SIGKILL);
        return wait();
    }

    /// True if it has ended.
    [[nodiscard]] bool ended() const noexcept { return status_.has_value(); }

    [[nodiscard]] std::string out() const { return bytes_of(out_).value_or(""); }
    [[nodiscard]] std::string err() const { return bytes_of(err_).value_or(""); }

    /// Waits up to `timeout` for standard output to have a line `line`.
    bool printed(std::string_view line, std::chrono::milliseconds timeout = 30s) {
        const auto deadline = std::chrono::steady_clock::now() + timeout;
        for (;;) {
            const std::vector<std::string> lines = lines_of(out());
            if (std::ranges::find(lines, line) != lines.end()) {
                return true;
            }
            if (wait(0ms) || std::chrono::steady_clock::now() >= deadline) {
                const std::vector<std::string> last = lines_of(out());
                return std::ranges::find(last, line) != last.end();
            }
            std::this_thread::sleep_for(2ms);
        }
    }

private:
    pid_t pid_ = 0;
    std::optional<int> status_;
    fs::path out_;
    fs::path err_;
};

/// A program that has run: its exit status (as Process::wait() gives it, or
/// -1 if it didn't end), and what it printed.
struct Finished {
    int status = -1;
    std::string out;
    std::string err;
};

/// Runs `program` with `args`, and waits for it.
inline Finished finished(const fs::path& scratch, std::string_view program,
                         const std::vector<std::string>& args, const RunOptions& options = {}) {
    Process process{scratch, program, args, options};
    Finished result;
    result.status = process.wait().value_or(-1);
    result.out = process.out();
    result.err = process.err();
    return result;
}

/// Runs ks-library with `args`.
inline Finished run_library(const fs::path& scratch, const std::vector<std::string>& args,
                            const RunOptions& options = {}) {
    return finished(scratch, kLibraryPath, args, options);
}

/// Runs ks-library with `--library-dir <library>` and `args`.
inline Finished run_library(const fs::path& scratch, const fs::path& library,
                            std::vector<std::string> args, const RunOptions& options = {}) {
    args.insert(args.begin(), {"--library-dir", library.string()});
    return run_library(scratch, args, options);
}

/// True if every line of `text` starts with `ks-library: `, and there's at
/// least one.
inline bool all_prefixed(const std::string& text) {
    const std::vector<std::string> lines = lines_of(text);
    return !lines.empty() && std::ranges::all_of(lines, [](const std::string& line) {
        return line.starts_with("ks-library: ");
    });
}

/// The helper program (library_helper.cpp), with `args`, running.
class Helper : public Process {
public:
    Helper(const fs::path& scratch, const std::vector<std::string>& args)
        : Process{scratch, kHelperPath, args} {}
};

/// One value from `sql`, read from the database at `path` directly.
inline std::int64_t query_int(const fs::path& path, const std::string& sql) {
    SQLite::Database db{path.string(), SQLite::OPEN_READWRITE};
    return db.execAndGet(sql).getInt64();
}

inline std::string query_text(const fs::path& path, const std::string& sql) {
    SQLite::Database db{path.string(), SQLite::OPEN_READWRITE};
    return db.execAndGet(sql).getString();
}

/// `PRAGMA integrity_check` on the database at `path`, opened read-only.
inline std::string integrity(const fs::path& path) {
    SQLite::Database db{path.string(), SQLite::OPEN_READONLY};
    return db.execAndGet("PRAGMA integrity_check").getString();
}

inline bool has_table(const SQLite::Database& db, const std::string& name) {
    SQLite::Statement query{db, "SELECT count(*) FROM sqlite_schema WHERE type = 'table' AND "
                                "name = ?"};
    query.bind(1, name);
    return query.executeStep() && query.getColumn(0).getInt() == 1;
}

/// The name a backup made at `time` has: `library-YYYYMMDDTHHMMSSZ.db`.
inline std::string backup_name(std::chrono::sys_seconds time) {
    const std::time_t seconds = std::chrono::system_clock::to_time_t(at(time));
    std::tm utc{};
    REQUIRE(::gmtime_r(&seconds, &utc) != nullptr);
    std::string name(32, '\0');
    const std::size_t length =
        std::strftime(name.data(), name.size(), "library-%Y%m%dT%H%M%SZ.db", &utc);
    name.resize(length);
    return name;
}

/// The backups in `library`'s backups folder: the files whose names match
/// requirement 14's pattern, sorted.
inline std::vector<std::string> backups(const fs::path& library) {
    static const std::regex kPattern{R"(library-[0-9]{8}T[0-9]{6}Z\.db)"};
    std::vector<std::string> names;
    const fs::path folder = library / "backups";
    std::error_code error;
    if (!fs::is_directory(folder, error)) {
        return names;
    }
    for (const auto& entry : fs::directory_iterator{folder}) {
        const std::string name = entry.path().filename().string();
        if (std::regex_match(name, kPattern)) {
            names.push_back(name);
        }
    }
    std::ranges::sort(names);
    return names;
}

/// The names of the files in `folder` that end with `suffix`.
inline std::vector<std::string> ending_with(const fs::path& folder, std::string_view suffix) {
    std::vector<std::string> names;
    std::error_code error;
    if (!fs::is_directory(folder, error)) {
        return names;
    }
    for (const auto& entry : fs::directory_iterator{folder}) {
        const std::string name = entry.path().filename().string();
        if (name.ends_with(suffix)) {
            names.push_back(name);
        }
    }
    return names;
}

/// A new library in `library`, at the program's version, opened by a writer at `time`
/// and closed again.
inline void create_library(const fs::path& library, std::chrono::sys_seconds time = kT0) {
    const std::expected<library::Database, library::OpenFailure> db =
        library::open_writer(library, true, at(time));
    REQUIRE(db.has_value());
}

} // namespace ks::library_core::test
