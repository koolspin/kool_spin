// SPDX-License-Identifier: GPL-3.0-or-later
// ks-library's command line (specs/library-core/spec.md requirements 23, 24,
// and 26; specs/library-jobs/spec.md requirement 17; specs/scanner/spec.md
// requirement 25; specs/search/spec.md requirement 14;
// specs/analysis-storage/spec.md requirement 21). Reads nothing but its
// arguments and the working directory given.

#include <ks/library_app/options.h>

#include "text.h"

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <expected>
#include <filesystem>
#include <format>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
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

/// `analyze-file`, with `files`, the words after it (specs/analysis-job/spec.md
/// requirement 27).
std::expected<Request, std::string> analyze_command(std::span<const std::string_view> files,
                                                    bool long_format, bool beats, bool waveform) {
    if (long_format) {
        return fail("--long goes only with folder list");
    }
    if (files.empty()) {
        return fail("analyze-file needs a file");
    }
    if (std::ranges::any_of(files, &std::string_view::empty)) {
        return fail("analyze-file needs paths that aren't empty");
    }
    return AnalyzeFiles{
        .files = {files.begin(), files.end()}, .beats = beats, .waveform = waveform};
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

/// `analyze`, with `folders`, the words after it
/// (specs/analysis-storage/spec.md requirement 21): each resolved as scan's
/// are, duplicates kept for library::analyze() to merge.
std::expected<Request, std::string>
analyze_tracks_command(std::span<const std::string_view> folders, bool long_format, bool all,
                       const std::filesystem::path& cwd) {
    if (long_format) {
        return fail("--long goes only with folder list");
    }
    if (std::ranges::any_of(folders, &std::string_view::empty)) {
        return fail("analyze needs paths that aren't empty");
    }
    AnalyzeTracks analyze{.all = all, .folders = {}};
    analyze.folders.reserve(folders.size());
    for (const std::string_view folder : folders) {
        analyze.folders.push_back(resolve(folder, cwd));
    }
    return analyze;
}

/// `search`, with `words`, the words after it (specs/search/spec.md
/// requirement 14): joined with one space each, and refused as
/// library::search() would refuse them.
std::expected<Request, std::string> search_command(std::span<const std::string_view> words,
                                                   bool long_format, bool full,
                                                   std::optional<std::size_t> limit) {
    if (long_format) {
        return fail("--long goes only with folder list");
    }
    if (full) {
        return fail("--full goes only with scan");
    }
    SearchFiles search{.query = {}, .limit = limit.value_or(library::kDefaultSearchLimit)};
    bool first = true;
    for (const std::string_view word : words) {
        // A query longer than the limit is refused below, so copying stops
        // once it's past it.
        if (search.query.size() > library::kMaxSearchQuerySize) {
            break;
        }
        if (!first) {
            search.query += ' ';
        }
        first = false;
        search.query += word;
    }
    if (const std::optional<std::string> problem = library::query_problem(search.query); problem) {
        return fail(std::format("bad query: {}", *problem));
    }
    return search;
}

/// The request named by `words`, the arguments that aren't options.
std::expected<Request, std::string> parse_command(std::span<const std::string_view> words,
                                                  bool long_format, bool full,
                                                  std::optional<std::size_t> limit, bool beats,
                                                  bool waveform, bool all,
                                                  const std::filesystem::path& cwd) {
    if (words.empty()) {
        return fail("no command");
    }
    if (words.front() != "analyze-file" && (beats || waveform)) {
        return fail("--beats and --waveform go only with analyze-file");
    }
    if (words.front() != "analyze" && all) {
        return fail("--all goes only with analyze");
    }
    if (words.front() == "search") {
        return search_command(words.subspan(1), long_format, full, limit);
    }
    if (limit) {
        return fail("--limit goes only with search");
    }
    if (words.front() == "scan") {
        return scan_command(words.subspan(1), long_format, full, cwd);
    }
    if (full) {
        return fail("--full goes only with scan");
    }
    if (words.front() == "analyze") {
        return analyze_tracks_command(words.subspan(1), long_format, all, cwd);
    }
    if (words.front() == "read") {
        return read_command(words.subspan(1), long_format);
    }
    if (words.front() == "analyze-file") {
        return analyze_command(words.subspan(1), long_format, beats, waveform);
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
    std::optional<std::filesystem::path> cache_dir;
    bool help = false;
    bool long_format = false;
    bool full = false;
    std::optional<std::size_t> limit;
    bool beats = false;
    bool waveform = false;
    bool all = false;
    std::vector<std::string_view> words;
};

/// Takes `--limit`'s value at args[at], moving `at` to it: a decimal number
/// from 1 to library::kMaxSearchLimit, digits only.
std::expected<void, std::string> take_limit(std::span<const std::string_view> args, std::size_t& at,
                                            std::optional<std::size_t>& limit) {
    if (limit) {
        return fail("--limit given twice");
    }
    if (at + 1 >= args.size()) {
        return fail("--limit needs a number");
    }
    ++at;
    const std::string_view value = args[at];
    std::size_t number = 0;
    const char* const last = std::to_address(value.end());
    const auto [end, error] = std::from_chars(std::to_address(value.begin()), last, number);
    if (value.empty() || error != std::errc{} || end != last || number < 1 ||
        number > library::kMaxSearchLimit) {
        return fail(std::format("--limit needs a number from 1 to {}, not '{}'",
                                library::kMaxSearchLimit, one_line(value)));
    }
    limit = number;
    return {};
}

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

/// Sets the flag `option` names, which may be given once.
std::expected<void, std::string> take_flag(std::string_view option, bool& flag) {
    if (flag) {
        return fail(std::format("{} given twice", option));
    }
    flag = true;
    return {};
}

std::expected<Split, std::string> split(std::span<const std::string_view> args,
                                        const std::filesystem::path& cwd) {
    Split out;
    auto& [library_dir, runtime_dir, cache_dir, help, long_format, full, limit, beats, waveform,
           all, words] = out;
    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::string_view arg = args[i];
        std::expected<void, std::string> taken;
        if (arg == "--library-dir" || arg == "--runtime-dir") {
            taken = take_folder(args, i, cwd, arg == "--library-dir" ? library_dir : runtime_dir);
        } else if (arg == "--cache-dir") {
            taken = take_folder(args, i, cwd, cache_dir);
        } else if (arg == "--all") {
            taken = take_flag(arg, all);
        } else if (arg == "--limit") {
            taken = take_limit(args, i, limit);
        } else if (arg == "--long") {
            taken = take_flag(arg, long_format);
        } else if (arg == "--full") {
            taken = take_flag(arg, full);
        } else if (arg == "--beats") {
            taken = take_flag(arg, beats);
        } else if (arg == "--waveform") {
            taken = take_flag(arg, waveform);
        } else if (arg == "--help") {
            taken = take_flag(arg, help);
        } else if (arg.starts_with("-")) {
            return fail(std::format("unknown option '{}'", one_line(arg)));
        } else {
            words.push_back(arg);
        }
        if (!taken) {
            return std::unexpected{std::move(taken.error())};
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
        return Invocation{.library_dir = std::nullopt,
                          .runtime_dir = std::nullopt,
                          .cache_dir = std::nullopt,
                          .request = Help{}};
    }
    auto request = parse_command(line->words, line->long_format, line->full, line->limit,
                                 line->beats, line->waveform, line->all, cwd);
    if (!request) {
        return std::unexpected{std::move(request.error())};
    }
    const bool reads = std::holds_alternative<ReadFiles>(*request) ||
                       std::holds_alternative<AnalyzeFiles>(*request);
    const bool analyzes = std::holds_alternative<AnalyzeTracks>(*request);
    const bool scans = std::holds_alternative<ScanFolders>(*request) || analyzes;
    if (reads && line->library_dir) {
        return fail("--library-dir doesn't go with read or analyze-file");
    }
    if (!reads && !scans && line->runtime_dir) {
        return fail("--runtime-dir goes only with read, analyze-file, scan, and analyze");
    }
    if (!analyzes && line->cache_dir) {
        return fail("--cache-dir goes only with analyze");
    }
    return Invocation{.library_dir = std::move(line->library_dir),
                      .runtime_dir = std::move(line->runtime_dir),
                      .cache_dir = std::move(line->cache_dir),
                      .request = std::move(*request)};
}

std::string usage() {
    return "usage: ks-library [--library-dir <path>] folder add <path>\n"
           "       ks-library [--library-dir <path>] folder remove <path>\n"
           "       ks-library [--library-dir <path>] folder list [--long]\n"
           "       ks-library [--runtime-dir <path>] read <file>...\n"
           "       ks-library [--runtime-dir <path>] analyze-file [--beats] [--waveform]\n"
           "                  <file>...\n"
           "       ks-library [--library-dir <path>] [--runtime-dir <path>] scan [--full]\n"
           "                  [<folder>...]\n"
           "       ks-library [--library-dir <path>] [--runtime-dir <path>]\n"
           "                  [--cache-dir <path>] analyze [--all] [<folder>...]\n"
           "       ks-library [--library-dir <path>] search [--limit <n>] [<word>...]\n"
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
           "  analyze-file [--beats] [--waveform] <file>...\n"
           "                         have kool_spin, which must be running, analyze\n"
           "                         each file, and print its audio's hash, its beat\n"
           "                         grid, its loudness, and its waveform's size;\n"
           "                         --beats adds every beat, and --waveform every\n"
           "                         waveform point; the library isn't touched\n"
           "  scan [--full] [<folder>...]\n"
           "                         bring the library up to date with the music\n"
           "                         folders named (default: every one); files that\n"
           "                         are new or changed are read by kool_spin, which\n"
           "                         must be running; --full reads every file again\n"
           "  analyze [--all] [<folder>...]\n"
           "                         have kool_spin, which must be running when there's\n"
           "                         work, analyze the tracks in the music folders\n"
           "                         named (default: every one) that were never\n"
           "                         analyzed, were analyzed by other versions, or\n"
           "                         whose cache file is missing; --all analyzes every\n"
           "                         track again\n"
           "  search [--limit <n>] [<word>...]\n"
           "                         list the files whose tags or path hold the words,\n"
           "                         by artist and title, one per line: artist, title,\n"
           "                         album, genre, BPM, key, and path, separated by\n"
           "                         tabs; \"a phrase\" in quotes, a word's start, and\n"
           "                         title:, artist:, album:, genre:, comment:,\n"
           "                         remixer:, label:, or path: before a word or\n"
           "                         phrase; --limit lists at most <n> files, from 1\n"
           "                         to 1000 (default: 200)\n"
           "\n"
           "Options:\n"
           "  --library-dir <path>   the library folder (default: kool_spin in the\n"
           "                         user's data folder)\n"
           "  --runtime-dir <path>   the folder that holds kool_spin's socket (default:\n"
           "                         kool_spin's own default)\n"
           "  --cache-dir <path>     the folder that holds the analyses' cache files\n"
           "                         (default: kool_spin in the user's cache folder)\n"
           "  --help                print this and exit\n";
}

} // namespace ks::library_app
