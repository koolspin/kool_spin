// SPDX-License-Identifier: GPL-3.0-or-later
// ks-library's command line (specs/library-core/spec.md requirements 23, 24,
// and 26; specs/library-jobs/spec.md requirement 17; specs/scanner/spec.md
// requirement 25). Reads nothing but its
// arguments and the working directory given.

#include <ks/library_app/options.h>

#include "text.h"

#include <algorithm>
#include <cstddef>
#include <expected>
#include <filesystem>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace ks::library_app {

namespace {

using Failure = std::unexpected<std::string>;

Failure fail(std::string message) {
    return Failure{std::move(message)};
}

/// `arg` made absolute against `cwd`, lexically.
std::filesystem::path resolve(std::string_view arg, const std::filesystem::path& cwd) {
    const std::filesystem::path given{arg};
    return (given.is_absolute() ? given : cwd / given).lexically_normal();
}

/// The one path a `folder add` or `folder remove` takes.
std::expected<std::filesystem::path, std::string> one_path(std::string_view command,
                                                           std::span<const std::string_view> words,
                                                           const std::filesystem::path& cwd) {
    if (words.size() != 1) {
        return fail(std::format("folder {} takes one path", command));
    }
    if (words.front().empty()) {
        return fail(std::format("folder {} needs a path that isn't empty", command));
    }
    return resolve(words.front(), cwd);
}

/// `read`, with `files`, the words after it.
std::expected<Request, std::string> read_command(std::span<const std::string_view> files,
                                                 bool long_format) {
    if (long_format) {
        return fail("--long goes only with folder list");
    }
    if (files.empty()) {
        return fail("read needs a file");
    }
    if (std::ranges::any_of(files, &std::string_view::empty)) {
        return fail("read needs paths that aren't empty");
    }
    return ReadFiles{.files = {files.begin(), files.end()}};
}

/// `scan`, with `folders`, the words after it (specs/scanner/spec.md
/// requirement 25): each resolved as `folder remove`'s path is.
std::expected<Request, std::string> scan_command(std::span<const std::string_view> folders,
                                                 bool long_format, bool full,
                                                 const std::filesystem::path& cwd) {
    if (long_format) {
        return fail("--long goes only with folder list");
    }
    if (std::ranges::any_of(folders, &std::string_view::empty)) {
        return fail("scan needs paths that aren't empty");
    }
    ScanFolders scan{.full = full, .folders = {}};
    scan.folders.reserve(folders.size());
    for (const std::string_view folder : folders) {
        scan.folders.push_back(resolve(folder, cwd));
    }
    return scan;
}

/// The request named by `words`, the arguments that aren't options.
std::expected<Request, std::string> parse_command(std::span<const std::string_view> words,
                                                  bool long_format, bool full,
                                                  const std::filesystem::path& cwd) {
    if (words.empty()) {
        return fail("no command");
    }
    if (words.front() == "scan") {
        return scan_command(words.subspan(1), long_format, full, cwd);
    }
    if (full) {
        return fail("--full goes only with scan");
    }
    if (words.front() == "read") {
        return read_command(words.subspan(1), long_format);
    }
    if (words.front() != "folder") {
        return fail(std::format("unknown command '{}'", one_line(words.front())));
    }
    if (words.size() < 2) {
        return fail("folder needs a command: add, remove, or list");
    }
    const std::string_view command = words[1];
    const std::span<const std::string_view> rest = words.subspan(2);
    if (command == "list") {
        if (!rest.empty()) {
            return fail("folder list takes no arguments but --long");
        }
        return FolderList{.long_format = long_format};
    }
    if (long_format) {
        return fail("--long goes only with folder list");
    }
    if (command == "add") {
        auto path = one_path(command, rest, cwd);
        if (!path) {
            return std::unexpected{std::move(path.error())};
        }
        return FolderAdd{.path = std::move(*path)};
    }
    if (command == "remove") {
        auto path = one_path(command, rest, cwd);
        if (!path) {
            return std::unexpected{std::move(path.error())};
        }
        return FolderRemove{.path = std::move(*path)};
    }
    return fail(std::format("unknown folder command '{}'", one_line(command)));
}

/// The options on a command line, and the words that aren't options.
struct Split {
    std::optional<std::filesystem::path> library_dir;
    std::optional<std::filesystem::path> runtime_dir;
    bool help = false;
    bool long_format = false;
    bool full = false;
    std::vector<std::string_view> words;
};

/// Takes the value of the folder option at args[at], moving `at` to it.
std::expected<void, std::string> take_folder(std::span<const std::string_view> args,
                                             std::size_t& at, const std::filesystem::path& cwd,
                                             std::optional<std::filesystem::path>& field) {
    const std::string_view option = args[at];
    if (field) {
        return fail(std::format("{} given twice", option));
    }
    if (at + 1 >= args.size()) {
        return fail(std::format("{} needs a folder", option));
    }
    ++at;
    if (args[at].empty()) {
        return fail(std::format("{} needs a folder that isn't empty", option));
    }
    field = resolve(args[at], cwd);
    return {};
}

std::expected<Split, std::string> split(std::span<const std::string_view> args,
                                        const std::filesystem::path& cwd) {
    Split out;
    auto& [library_dir, runtime_dir, help, long_format, full, words] = out;
    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::string_view arg = args[i];
        if (arg == "--library-dir" || arg == "--runtime-dir") {
            if (auto taken =
                    take_folder(args, i, cwd, arg == "--library-dir" ? library_dir : runtime_dir);
                !taken) {
                return std::unexpected{std::move(taken.error())};
            }
        } else if (arg == "--long") {
            if (long_format) {
                return fail("--long given twice");
            }
            long_format = true;
        } else if (arg == "--full") {
            if (full) {
                return fail("--full given twice");
            }
            full = true;
        } else if (arg == "--help") {
            if (help) {
                return fail("--help given twice");
            }
            help = true;
        } else if (arg.starts_with("-")) {
            return fail(std::format("unknown option '{}'", one_line(arg)));
        } else {
            words.push_back(arg);
        }
    }
    return out;
}

} // namespace

std::expected<Invocation, std::string> parse(std::span<const std::string_view> args,
                                             const std::filesystem::path& cwd) {
    auto line = split(args, cwd);
    if (!line) {
        return std::unexpected{std::move(line.error())};
    }
    if (line->help) {
        if (args.size() != 1) {
            return fail("--help goes alone");
        }
        return Invocation{
            .library_dir = std::nullopt, .runtime_dir = std::nullopt, .request = Help{}};
    }
    auto request = parse_command(line->words, line->long_format, line->full, cwd);
    if (!request) {
        return std::unexpected{std::move(request.error())};
    }
    const bool reads = std::holds_alternative<ReadFiles>(*request);
    const bool scans = std::holds_alternative<ScanFolders>(*request);
    if (reads && line->library_dir) {
        return fail("--library-dir doesn't go with read");
    }
    if (!reads && !scans && line->runtime_dir) {
        return fail("--runtime-dir goes only with read and scan");
    }
    return Invocation{.library_dir = std::move(line->library_dir),
                      .runtime_dir = std::move(line->runtime_dir),
                      .request = std::move(*request)};
}

std::string usage() {
    return "usage: ks-library [--library-dir <path>] folder add <path>\n"
           "       ks-library [--library-dir <path>] folder remove <path>\n"
           "       ks-library [--library-dir <path>] folder list [--long]\n"
           "       ks-library [--runtime-dir <path>] read <file>...\n"
           "       ks-library [--library-dir <path>] [--runtime-dir <path>] scan [--full]\n"
           "                  [<folder>...]\n"
           "       ks-library --help\n"
           "\n"
           "Manages kool_spin's music library.\n"
           "\n"
           "Commands:\n"
           "  folder add <path>      add a music folder to the library\n"
           "  folder remove <path>   remove a music folder from the library\n"
           "  folder list [--long]   list the music folders; --long adds when each\n"
           "                         was added (UTC)\n"
           "  read <file>...         have kool_spin, which must be running, read each\n"
           "                         file, and print its tags, its audio's format, and\n"
           "                         its audio's hash; the library isn't touched\n"
           "  scan [--full] [<folder>...]\n"
           "                         bring the library up to date with the music\n"
           "                         folders named (default: every one); files that\n"
           "                         are new or changed are read by kool_spin, which\n"
           "                         must be running; --full reads every file again\n"
           "\n"
           "Options:\n"
           "  --library-dir <path>   the library folder (default: kool_spin in the\n"
           "                         user's data folder)\n"
           "  --runtime-dir <path>   the folder that holds kool_spin's socket (default:\n"
           "                         kool_spin's own default)\n"
           "  --help                 print this and exit\n";
}

} // namespace ks::library_app
