// SPDX-License-Identifier: GPL-3.0-or-later
// The search query's fuzz target (specs/search/spec.md requirement 21).
// Built only under the fuzz preset. Its seed inputs (query-seeds/) start it
// from words, phrases, filters, and FTS5's own syntax.
//
// Each input is a query, searched for in a small generated library: the
// search must never crash, and must answer as answer_allowed()
// (query_check.h) says: results, or BadQuery only for a query that isn't
// valid UTF-8 or is too long; never a database error.

#include <ks/library/database.h>
#include <ks/library/folders.h>
#include <ks/library/search.h>

#include "generator.h"
#include "query_check.h"
#include <SQLiteCpp/SQLiteCpp.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <expected>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>

namespace {

namespace fs = std::filesystem;

/// A library of 300 generated files, made once, in a temporary folder that's
/// left behind when the fuzzer exits; and a reader of it.
const ks::library::Database& library() {
    static const std::unique_ptr<ks::library::Database> reader = [] {
        std::string pattern = (fs::temp_directory_path() / "ks-search-fuzz-XXXXXX").string();
        if (::mkdtemp(pattern.data()) == nullptr) {
            std::abort();
        }
        const fs::path dir = fs::canonical(pattern);
        const fs::path music = dir / "music";
        fs::create_directories(music);
        const auto now = std::chrono::system_clock::now();
        {
            std::expected<ks::library::Database, ks::library::OpenFailure> writer =
                ks::library::open_writer(dir / "library", true, now);
            if (!writer || !ks::library::add_music_folder(*writer, music, now)) {
                std::abort();
            }
            try {
                ks::search::test::write_files(*writer->connection(), 1,
                                              ks::search::test::generate(1, 300), 0);
            } catch (...) {
                std::abort();
            }
        }
        std::expected<ks::library::Database, ks::library::OpenFailure> opened =
            ks::library::open_reader(dir / "library", true, now);
        if (!opened) {
            std::abort();
        }
        return std::make_unique<ks::library::Database>(std::move(*opened));
    }();
    return *reader;
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): libFuzzer's bytes as text
    const std::string_view query{reinterpret_cast<const char*>(data), size};
    const auto answer = ks::library::search(library(), query);
    if (!ks::search::test::answer_allowed(query, answer)) {
        std::abort();
    }
    return 0;
}
