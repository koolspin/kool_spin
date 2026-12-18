// SPDX-License-Identifier: GPL-3.0-or-later
// The helper program of specs/analysis-storage/spec.md's acceptance tests,
// which they kill, or time against:
//
//   scan <library> <music>             adds <music> to the library in
//                                      <library>, if it isn't there, and scans
//                                      the library with the scanner's fake
//                                      reader (fake_reader.h). Prints "whole"
//                                      or "not whole".
//   analyze <library> <cache>          analyzes the library, with its cache
//                                      in <cache>, with the fake analyst
//                                      (fake_analyst.h). Prints "analyzing"
//                                      when the first track is about to be
//                                      asked for, "batch <n>" after each batch
//                                      commits, with the tracks written so
//                                      far, and at the end "asked <n>", the
//                                      tracks asked for, "whole" or "not
//                                      whole", and describe()'s line.
//
// Exits with status 0 if it did that, and 1 with a line on standard error if
// not.

#include <ks/library/analysis_cache.h>
#include <ks/library/analyze.h>
#include <ks/library/database.h>
#include <ks/library/folders.h>
#include <ks/library/scan.h>

#include "fake_analyst.h"
#include "fake_reader.h"
#include <unistd.h>

#include <chrono>
#include <cstddef>
#include <exception>
#include <expected>
#include <filesystem>
#include <iostream>
#include <memory>
#include <span>
#include <string>
#include <string_view>

namespace {

namespace fs = std::filesystem;
namespace library = ks::library;

void say(std::string_view line) {
    std::cout << line << '\n' << std::flush;
}

int failed(std::string_view why) {
    std::cerr << "ks_storage_helper: " << why << '\n';
    return 1;
}

int scan(const fs::path& folder, const fs::path& music) {
    std::expected<library::Database, library::OpenFailure> db = library::open_writer(folder, true);
    if (!db) {
        return failed(db.error().message);
    }
    const std::expected<library::Added, library::FolderFailure> added =
        library::add_music_folder(*db, music, std::chrono::system_clock::now());
    if (!added) {
        return failed(added.error().message);
    }
    const auto state = std::make_shared<ks::scanner::test::FakeState>();
    const std::expected<library::ScanReport, library::ScanFailure> report =
        library::scan(*db, library::ScanOptions{}, ks::scanner::test::fake_connect(state));
    if (!report) {
        return failed(report.error().message);
    }
    say(report->whole ? "whole" : "not whole");
    return 0;
}

int analyze(const fs::path& folder, const fs::path& cache) {
    const std::expected<void, std::string> prepared = library::prepare_cache_folder(cache, true);
    if (!prepared) {
        return failed(prepared.error());
    }
    std::expected<library::Database, library::OpenFailure> db = library::open_writer(folder, true);
    if (!db) {
        return failed(db.error().message);
    }
    const auto state = std::make_shared<ks::analysis_storage::test::FakeAnalystState>();
    const library::ConnectAnalyst connect =
        [state]() -> std::expected<std::unique_ptr<library::Analyst>, std::string> {
        say("analyzing");
        return std::make_unique<ks::analysis_storage::test::FakeAnalyst>(state);
    };
    library::AnalyzeOptions options;
    std::size_t written = 0;
    options.on_commit = [&written](std::size_t tracks) {
        written += tracks;
        say("batch " + std::to_string(written));
    };
    const std::expected<library::AnalyzeReport, library::AnalyzeFailure> report =
        library::analyze(*db, cache, options, connect);
    if (!report) {
        return failed(report.error().message);
    }
    say("asked " + std::to_string(state->asks().size()));
    say(report->whole ? "whole" : "not whole");
    say(library::describe(report->counts));
    return 0;
}

int run(std::span<char*> args) {
    const std::string_view mode = args.size() > 1 ? std::string_view{args[1]} : "";
    if (mode == "scan" && args.size() == 4) {
        return scan(fs::path{args[2]}, fs::path{args[3]});
    }
    if (mode == "analyze" && args.size() == 4) {
        return analyze(fs::path{args[2]}, fs::path{args[3]});
    }
    return failed("usage: ks_storage_helper scan <library> <music> | analyze <library> <cache>");
}

} // namespace

int main(int argc, char** argv) {
    // A run that hangs ends here, not in the test's deadline.
    ::alarm(600);
    try {
        return run(std::span<char*>{argv, static_cast<std::size_t>(argc)});
    } catch (const std::exception& error) {
        return failed(error.what());
    }
}
