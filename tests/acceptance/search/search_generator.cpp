// SPDX-License-Identifier: GPL-3.0-or-later
// ks_search_generator <library-dir> <music-folder> <count> [<seed>]
//
// Writes a synthetic library (specs/search/spec.md requirement 19): the
// music folder, created if it must be, added to the library in
// <library-dir>, and <count> generated files in it, from <seed> (default 1),
// in one transaction. Then `ks-library --library-dir <library-dir> search`
// searches it. Prints `generated <count> files`, and exits with status 0;
// otherwise prints why on standard error, and exits with status 1, or 2 for
// a usage error.

#include <ks/library/database.h>
#include <ks/library/folders.h>

#include "generator.h"
#include <SQLiteCpp/SQLiteCpp.h>

#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <expected>
#include <filesystem>
#include <iostream>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>

namespace {

namespace fs = std::filesystem;

std::optional<std::uint64_t> number(std::string_view text) {
    std::uint64_t value = 0;
    const char* const first = std::to_address(text.begin());
    const char* const last = std::to_address(text.end());
    const auto [end, error] = std::from_chars(first, last, value);
    if (error != std::errc{} || end != last) {
        return std::nullopt;
    }
    return value;
}

int generate(const fs::path& library, const fs::path& music, std::size_t count,
             std::uint64_t seed) {
    const auto now = std::chrono::system_clock::now();
    std::error_code error;
    fs::create_directories(music, error);
    if (error) {
        std::cerr << "ks_search_generator: can't create " << music << ": " << error.message()
                  << '\n';
        return 1;
    }
    std::expected<ks::library::Database, ks::library::OpenFailure> db =
        ks::library::open_writer(library, true, now);
    if (!db) {
        std::cerr << "ks_search_generator: " << db.error().message << '\n';
        return 1;
    }
    const std::expected<ks::library::Added, ks::library::FolderFailure> added =
        ks::library::add_music_folder(*db, music, now);
    if (!added) {
        std::cerr << "ks_search_generator: " << added.error().message << '\n';
        return 1;
    }
    try {
        SQLite::Database& connection = *db->connection();
        SQLite::Statement folder{connection, "SELECT id FROM music_folders WHERE path = ?"};
        folder.bind(1, added->path);
        if (!folder.executeStep()) {
            std::cerr << "ks_search_generator: the music folder isn't in the library\n";
            return 1;
        }
        const std::int64_t folder_id = folder.getColumn(0).getInt64();
        const std::int64_t seconds =
            std::chrono::duration_cast<std::chrono::seconds>(now.time_since_epoch()).count();
        ks::search::test::write_files(connection, folder_id,
                                      ks::search::test::generate(seed, count), seconds);
    } catch (const std::exception& e) {
        std::cerr << "ks_search_generator: " << e.what() << '\n';
        return 1;
    }
    std::cout << "generated " << count << " files\n";
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    const std::span<char*> args{argv, static_cast<std::size_t>(argc)};
    if (args.size() != 4 && args.size() != 5) {
        std::cerr << "usage: ks_search_generator <library-dir> <music-folder> <count> [<seed>]\n";
        return 2;
    }
    const std::optional<std::uint64_t> count = number(args[3]);
    const std::optional<std::uint64_t> seed = args.size() == 5 ? number(args[4]) : 1;
    if (!count || !seed) {
        std::cerr << "ks_search_generator: <count> and <seed> are decimal numbers\n";
        return 2;
    }
    return generate(fs::absolute(args[1]), fs::absolute(args[2]), static_cast<std::size_t>(*count),
                    *seed);
}
