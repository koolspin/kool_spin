// SPDX-License-Identifier: GPL-3.0-or-later
// ks-library's argument parser's fuzz target (specs/library-core/spec.md
// requirement 24). Built only under the fuzz preset.
//
// The input is split into arguments at NUL bytes. The parser must never
// crash, and every command line it accepts must have a command, with
// absolute, non-empty paths.

#include <ks/library_app/options.h>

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
