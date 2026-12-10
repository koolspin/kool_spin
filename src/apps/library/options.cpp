// SPDX-License-Identifier: GPL-3.0-or-later
// ks-library's command line (specs/library-core/spec.md requirements 23, 24,
// and 26). Reads nothing but its arguments and the working directory given.

#include <ks/library_app/options.h>

#include <cstddef>
#include <expected>
#include <filesystem>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ks::library_app {

namespace {

using Failure = std::unexpected<std::string>;

Failure fail(std::string message) {
    return Failure{std::move(message)};
}

/// `text` on one line: control characters and DEL as `\xNN`.
std::string printable(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (const char c : text) {
        const auto byte = static_cast<unsigned char>(c);
        if (byte < 0x20U || byte == 0x7FU) {
            out += std::format("\\x{:02X}", byte);
        } else {
            out += c;
        }
    }
    return out;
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

/// The request named by `words`, the arguments that aren't options.
std::expected<Request, std::string> parse_command(std::span<const std::string_view> words,
                                                  bool long_format,
                                                  const std::filesystem::path& cwd) {
    if (words.empty()) {
        return fail("no command");
    }
    if (words.front() != "folder") {
        return fail(std::format("unknown command '{}'", printable(words.front())));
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
    return fail(std::format("unknown folder command '{}'", printable(command)));
}

/// The options on a command line, and the words that aren't options.
struct Split {
    std::optional<std::filesystem::path> library_dir;
    bool help = false;
    bool long_format = false;
    std::vector<std::string_view> words;
};

std::expected<Split, std::string> split(std::span<const std::string_view> args,
                                        const std::filesystem::path& cwd) {
    Split out;
    auto& [library_dir, help, long_format, words] = out;
    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::string_view arg = args[i];
        if (arg == "--library-dir") {
            if (library_dir) {
                return fail("--library-dir given twice");
            }
            if (i + 1 >= args.size()) {
                return fail("--library-dir needs a folder");
            }
            ++i;
            if (args[i].empty()) {
                return fail("--library-dir needs a folder that isn't empty");
            }
            library_dir = resolve(args[i], cwd);
        } else if (arg == "--long") {
            if (long_format) {
                return fail("--long given twice");
            }
            long_format = true;
        } else if (arg == "--help") {
            if (help) {
                return fail("--help given twice");
            }
            help = true;
        } else if (arg.starts_with("-")) {
            return fail(std::format("unknown option '{}'", printable(arg)));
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
    auto request = parse_command(line->words, line->long_format, cwd);
    if (!request) {
        return std::unexpected{std::move(request.error())};
    }
    return Invocation{.library_dir = std::move(line->library_dir),
                      .runtime_dir = std::nullopt,
                      .request = std::move(*request)};
}

std::string usage() {
    return "usage: ks-library [--library-dir <path>] folder add <path>\n"
           "       ks-library [--library-dir <path>] folder remove <path>\n"
           "       ks-library [--library-dir <path>] folder list [--long]\n"
           "       ks-library --help\n"
           "\n"
           "Manages kool_spin's music library.\n"
           "\n"
           "Commands:\n"
           "  folder add <path>      add a music folder to the library\n"
           "  folder remove <path>   remove a music folder from the library\n"
           "  folder list [--long]   list the music folders; --long adds when each\n"
           "                         was added (UTC)\n"
           "\n"
           "Options:\n"
           "  --library-dir <path>   the library folder (default: kool_spin in the\n"
           "                         user's data folder)\n"
           "  --help                 print this and exit\n";
}

} // namespace ks::library_app
