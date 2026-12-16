// SPDX-License-Identifier: GPL-3.0-or-later
// ks-library's argument parser's fuzz target (specs/library-core/spec.md
// requirement 24; specs/library-jobs/spec.md requirement 17;
// specs/scanner/spec.md requirement 31; specs/search/spec.md requirement
// 21; specs/analysis-job/spec.md requirement 27; specs/analysis-storage/spec.md
// requirement 32). Built only under the fuzz preset. Its seed inputs
// (args-seeds/) start it at each command, scan's, search's, analyze-file's,
// and analyze's included.
//
// The input is split into arguments at NUL bytes. The parser must never
// crash, and every command line it accepts must have a command, with
// absolute, non-empty paths, except read's and analyze-file's files, which
// are as given. Only read, analyze-file, scan, and analyze take a runtime
// directory, only analyze takes a cache folder, and read and analyze-file
// take no library folder.
// A search's query is valid UTF-8, within its size, and its limit in range.

#include <ks/library/search.h>
#include <ks/library_app/options.h>

#include "query_check.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace {

namespace app = ks::library_app;

bool is_absolute_path(const std::filesystem::path& path) {
    return !path.empty() && path.is_absolute();
}

bool accepted_is_allowed(const app::Invocation& invocation) {
    if (invocation.library_dir && !is_absolute_path(*invocation.library_dir)) {
        return false;
    }
    if (invocation.cache_dir && (!is_absolute_path(*invocation.cache_dir) ||
                                 !std::holds_alternative<app::AnalyzeTracks>(invocation.request))) {
        return false;
    }
    if (const auto* const read = std::get_if<app::ReadFiles>(&invocation.request)) {
        return !invocation.library_dir &&
               (!invocation.runtime_dir || is_absolute_path(*invocation.runtime_dir)) &&
               !read->files.empty() &&
               std::ranges::none_of(read->files, [](const std::string& f) { return f.empty(); });
    }
    if (const auto* const analyze = std::get_if<app::AnalyzeFiles>(&invocation.request)) {
        return !invocation.library_dir &&
               (!invocation.runtime_dir || is_absolute_path(*invocation.runtime_dir)) &&
               !analyze->files.empty() &&
               std::ranges::none_of(analyze->files, [](const std::string& f) { return f.empty(); });
    }
    if (invocation.runtime_dir && !is_absolute_path(*invocation.runtime_dir)) {
        return false;
    }
    if (const auto* const scan = std::get_if<app::ScanFolders>(&invocation.request)) {
        return std::ranges::all_of(scan->folders, is_absolute_path);
    }
    if (const auto* const analyze = std::get_if<app::AnalyzeTracks>(&invocation.request)) {
        return std::ranges::all_of(analyze->folders, is_absolute_path);
    }
    if (invocation.runtime_dir) {
        return false;
    }
    if (const auto* const search = std::get_if<app::SearchFiles>(&invocation.request)) {
        return search->limit >= 1 && search->limit <= ks::library::kMaxSearchLimit &&
               search->query.size() <= ks::library::kMaxSearchQuerySize &&
               ks::search::test::valid_utf8(search->query);
    }
    if (const auto* const add = std::get_if<app::FolderAdd>(&invocation.request)) {
        return is_absolute_path(add->path);
    }
    if (const auto* const remove = std::get_if<app::FolderRemove>(&invocation.request)) {
        return is_absolute_path(remove->path);
    }
    return std::holds_alternative<app::FolderList>(invocation.request) ||
           std::holds_alternative<app::Help>(invocation.request);
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    std::vector<std::string> storage;
    std::string current;
    for (std::size_t i = 0; i < size; ++i) {
        if (data[i] == 0) {
            storage.push_back(current);
            current.clear();
        } else {
            current.push_back(static_cast<char>(data[i]));
        }
    }
    storage.push_back(current);
    std::vector<std::string_view> args;
    args.reserve(storage.size());
    for (const std::string& arg : storage) {
        args.emplace_back(arg);
    }
    const auto parsed = app::parse(args, "/work");
    if (parsed && !accepted_is_allowed(*parsed)) {
        std::abort();
    }
    return 0;
}
