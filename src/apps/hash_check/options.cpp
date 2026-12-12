// SPDX-License-Identifier: GPL-3.0-or-later
#include <ks/hash_check_app/options.h>

#include <cstddef>
#include <expected>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ks::hash_check_app {

namespace {

/// The arguments after the command: the folders. None may be empty.
std::expected<std::vector<std::filesystem::path>, std::string>
folders_of(std::span<const std::string_view> args) {
    std::vector<std::filesystem::path> folders;
    for (const std::string_view arg : args) {
        if (arg.empty()) {
            return std::unexpected{std::string{"a folder can't be an empty path"}};
        }
        folders.emplace_back(arg);
    }
    return folders;
}

} // namespace

std::expected<Invocation, std::string> parse_args(std::span<const std::string_view> args) {
    Invocation invocation;
    std::size_t next = 0;
    // Options come before the command.
    while (next < args.size() && args[next].starts_with("-")) {
        const std::string_view option = args[next];
        if (option == "--help") {
            return Invocation{.request = Help{}, .temp_dir = std::nullopt};
        }
        if (option != "--temp-dir") {
            return std::unexpected{"unknown option: " + std::string{option}};
        }
        if (invocation.temp_dir) {
            return std::unexpected{std::string{"--temp-dir is given twice"}};
        }
        if (next + 1 >= args.size() || args[next + 1].empty()) {
            return std::unexpected{std::string{"--temp-dir needs a folder"}};
        }
        invocation.temp_dir = std::filesystem::path{args[next + 1]};
        next += 2;
    }
    if (next >= args.size()) {
        return std::unexpected{std::string{"no command: retag or compare (see --help)"}};
    }
    const std::string_view command = args[next];
    const std::expected<std::vector<std::filesystem::path>, std::string> folders =
        folders_of(args.subspan(next + 1));
    if (!folders) {
        return std::unexpected{folders.error()};
    }
    if (command == "retag") {
        if (folders->empty()) {
            return std::unexpected{std::string{"retag needs at least one folder"}};
        }
        invocation.request = Retag{.folders = *folders};
        return invocation;
    }
    if (command == "compare") {
        if (folders->size() != 2) {
            return std::unexpected{std::string{"compare needs two folders: <before> <after>"}};
        }
        invocation.request = Compare{.before = folders->front(), .after = folders->back()};
        return invocation;
    }
    return std::unexpected{"unknown command: " + std::string{command}};
}

std::string usage() {
    return R"(usage: ks-hash-check [--temp-dir <folder>] retag <folder>...
       ks-hash-check compare <before> <after>
       ks-hash-check --help

Checks whether retagging a music file changes its audio hash, the identity
kool_spin's library gives a track. It never writes to the files it checks.

Commands:
  retag <folder>...         for every file under the folders, retag four
                            copies with TagLib (a longer title, a shorter
                            title, a cover picture, and every tag removed),
                            and compare each copy's hash with the original's
  compare <before> <after>  compare each file under <before> with the file at
                            the same path under <after>: for files retagged
                            by other software

Options:
  --temp-dir <folder>  where retag makes its copies, one file at a time
                       (default: the system's temporary folder)
  --help               print this and exit

It prints a block for each file whose hash changed, with where its packets
differ and the file's shapes (the tags and bytes around its audio), then a
summary. Exit codes: 0 no hash changed and nothing failed, 1 otherwise, 2
usage error.
)";
}

} // namespace ks::hash_check_app
