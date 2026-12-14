// SPDX-License-Identifier: GPL-3.0-or-later
// The hardware-tier test of specs/search/spec.md: a search over 100,000
// generated files takes under 20 ms at p95, on the reference machines
// (docs/process.md, "Timing: CI and the hardware tier"). It skips itself
// everywhere else.

#include <ks/library/database.h>
#include <ks/library/folders.h>
#include <ks/library/search.h>

#include "generator.h"
#include "hardware.h"
#include "search_support.h"
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <expected>
#include <filesystem>
#include <string>
#include <vector>

TEST_CASE("Search: timing 100000 files", "[search][hardware]") {
    ks::test::hardware_test_only();
    using ks::library_core::test::at;
    using ks::library_core::test::kT0;

    constexpr std::size_t kFiles = 100'000;
    const std::vector<ks::search::test::GeneratedFile> files =
        ks::search::test::generate(1, kFiles);
    const std::vector<std::string> queries = ks::search::test::timing_queries(files, 1);
    REQUIRE(queries.size() >= 1'000);

    const ks::search::test::SearchLibrary lib;
    {
        ks::library::Database db = lib.writer();
        const std::filesystem::path music = lib.folder("music");
        ks::library_core::test::make_folder(music);
        REQUIRE(ks::library::add_music_folder(db, music, at(kT0)).has_value());
        REQUIRE_NOTHROW(ks::search::test::write_files(*db.connection(), 1, files,
                                                      kT0.time_since_epoch().count()));
    }
    const std::expected<ks::library::Database, ks::library::OpenFailure> db =
        ks::library::open_reader(lib.library(), true, at(kT0));
    REQUIRE(db.has_value());

    // One untimed pass, to warm the caches; then each query timed once.
    for (const std::string& query : queries) {
        REQUIRE(ks::library::search(*db, query).has_value());
    }
    std::vector<double> took;
    took.reserve(queries.size());
    for (const std::string& query : queries) {
        const auto begin = std::chrono::steady_clock::now();
        const auto results = ks::library::search(*db, query);
        const std::chrono::duration<double, std::milli> elapsed =
            std::chrono::steady_clock::now() - begin;
        REQUIRE(results.has_value());
        took.push_back(elapsed.count());
    }
    std::ranges::sort(took);
    const auto percentile = [&](std::size_t percent) {
        return took.at(std::min(took.size() - 1, (took.size() * percent) / 100));
    };

    constexpr double kLimit = 20.0;
    ks::test::report_measurement("search p50 over 100,000 files", percentile(50), "ms", kLimit);
    ks::test::report_measurement("search p95 over 100,000 files", percentile(95), "ms", kLimit);
    ks::test::report_measurement("search slowest over 100,000 files", took.back(), "ms", kLimit);
    CHECK(percentile(95) < kLimit);
}
