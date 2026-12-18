// SPDX-License-Identifier: GPL-3.0-or-later
// ks-library's work (specs/library-core/spec.md requirements 4, 5, and 20 to
// 27): picks the library folder, opens the database as a writer or a reader,
// does one command, and reports. Installs no signal handlers (requirement
// 27): every change is a transaction, so being killed at any moment is safe.

#include <ks/library_app/run.h>

#include <ks/ipc/messages.h>
#include <ks/ipc/runtime_dir.h>
#include <ks/library/analysis_cache.h>
#include <ks/library/database.h>
#include <ks/library/folders.h>
#include <ks/library/paths.h>
#include <ks/library/search.h>

#include "analyze.h"
#include "read.h"
#include "scan.h"
#include "text.h"

#include <chrono>
#include <cstddef>
#include <expected>
#include <filesystem>
#include <format>
#include <optional>
#include <ostream>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <variant>
#include <vector>

namespace ks::library_app {

namespace {

int fail(std::ostream& err, std::string_view message) {
    err << "ks-library: " << one_line(message) << '\n';
    return kExitFailed;
}

/// Flushes the results, and fails if they couldn't be written.
int finish(std::ostream& out, std::ostream& err) {
    out.flush();
    if (!out) {
        return fail(err, "can't write to standard output");
    }
    return kExitOk;
}

/// The library folder, and whether `--library-dir` named it (requirement 4).
struct Folder {
    std::filesystem::path path;
    bool named = false;
};

std::expected<Folder, std::string> pick_folder(const Invocation& invocation) {
    if (invocation.library_dir) {
        if (!invocation.library_dir->is_absolute()) {
            // Only when the working directory couldn't be read (main_entry()).
            return std::unexpected{std::format("can't make the library folder's path absolute: {}",
                                               invocation.library_dir->string())};
        }
        return Folder{.path = *invocation.library_dir, .named = true};
    }
    std::optional<std::filesystem::path> path = library::default_library_directory_path();
    if (!path) {
        return std::unexpected{
            std::string{"no library folder: HOME isn't set, and the user database has no home "
                        "directory; name one with --library-dir"}};
    }
    return Folder{.path = std::move(*path), .named = false};
}

/// A path a command was given, which must be absolute.
std::optional<std::string> check_absolute(const std::filesystem::path& path) {
    if (path.is_absolute()) {
        return std::nullopt;
    }
    // Only when the working directory couldn't be read (main_entry()).
    return std::format("can't make the path absolute: {}", path.string());
}

void warn(std::ostream& err, const library::Database& database) {
    if (const std::optional<std::string>& warning = database.warning(); warning) {
        err << "ks-library: warning: " << one_line(*warning) << '\n';
    }
}

int folder_add(const Folder& folder, const FolderAdd& add, std::ostream& out, std::ostream& err) {
    if (const std::optional<std::string> problem = check_absolute(add.path); problem) {
        return fail(err, *problem);
    }
    std::expected<library::Database, library::OpenFailure> database =
        library::open_writer(folder.path, folder.named);
    if (!database) {
        return fail(err, database.error().message);
    }
    warn(err, *database);
    const std::expected<library::Added, library::FolderFailure> added =
        library::add_music_folder(*database, add.path, std::chrono::system_clock::now());
    if (!added) {
        return fail(err, added.error().message);
    }
    out << (added->already ? "already in the library: " : "added ") << added->path << '\n';
    return finish(out, err);
}

int folder_remove(const Folder& folder, const FolderRemove& remove, std::ostream& out,
                  std::ostream& err) {
    if (const std::optional<std::string> problem = check_absolute(remove.path); problem) {
        return fail(err, *problem);
    }
    std::expected<library::Database, library::OpenFailure> database =
        library::open_writer(folder.path, folder.named);
    if (!database) {
        return fail(err, database.error().message);
    }
    warn(err, *database);
    const std::expected<std::string, library::FolderFailure> removed =
        library::remove_music_folder(*database, remove.path);
    if (!removed) {
        return fail(err, removed.error().message);
    }
    out << "removed " << *removed << '\n';
    return finish(out, err);
}

int folder_list(const Folder& folder, const FolderList& list, std::ostream& out,
                std::ostream& err) {
    const std::expected<library::Database, library::OpenFailure> database =
        library::open_reader(folder.path, folder.named);
    if (!database) {
        return fail(err, database.error().message);
    }
    warn(err, *database);
    const std::expected<std::vector<library::MusicFolder>, library::FolderFailure> folders =
        library::music_folders(*database);
    if (!folders) {
        return fail(err, folders.error().message);
    }
    for (const library::MusicFolder& music : *folders) {
        if (list.long_format) {
            out << std::format("{:%Y-%m-%dT%H:%M:%SZ}  ", music.added_at);
        }
        out << music.path << '\n';
    }
    return finish(out, err);
}

int scan(const Folder& folder, const Invocation& invocation, const ScanFolders& request,
         std::ostream& out, std::ostream& err) {
    // kool_spin's runtime directory, as `ks-library read` finds it
    // (specs/scanner/spec.md requirement 23), checked before anything opens.
    const std::filesystem::path dir =
        invocation.runtime_dir.value_or(ipc::default_runtime_directory_path());
    if (const std::optional<std::string> problem = check_absolute(dir); problem) {
        return fail(err, *problem);
    }
    for (const std::filesystem::path& path : request.folders) {
        if (const std::optional<std::string> problem = check_absolute(path); problem) {
            return fail(err, *problem);
        }
    }
    std::expected<library::Database, library::OpenFailure> database =
        library::open_writer(folder.path, folder.named);
    if (!database) {
        return fail(err, database.error().message);
    }
    warn(err, *database);
    return scan_folders(*database, dir, request, out, err);
}

/// `analyze` (specs/analysis-storage/spec.md requirements 5, 20, 21, and 23):
/// the paths are checked, and the cache folder made and checked, before the
/// library is opened.
int analyze(const Invocation& invocation, const AnalyzeTracks& request, std::ostream& out,
            std::ostream& err) {
    const std::filesystem::path dir =
        invocation.runtime_dir.value_or(ipc::default_runtime_directory_path());
    if (const std::optional<std::string> problem = check_absolute(dir); problem) {
        return fail(err, *problem);
    }
    for (const std::filesystem::path& path : request.folders) {
        if (const std::optional<std::string> problem = check_absolute(path); problem) {
            return fail(err, *problem);
        }
    }
    const bool named = invocation.cache_dir.has_value();
    std::optional<std::filesystem::path> cache = invocation.cache_dir;
    if (!cache) {
        cache = library::default_cache_directory_path();
        if (!cache) {
            return fail(err, "no cache folder: HOME isn't set, and the user database has no home "
                             "directory; name one with --cache-dir");
        }
    } else if (!cache->is_absolute()) {
        // Only when the working directory couldn't be read (main_entry()).
        return fail(
            err, std::format("can't make the cache folder's path absolute: {}", cache->string()));
    }
    if (const std::expected<void, std::string> prepared =
            library::prepare_cache_folder(*cache, named);
        !prepared) {
        return fail(err, prepared.error());
    }

    const std::expected<Folder, std::string> folder = pick_folder(invocation);
    if (!folder) {
        return fail(err, folder.error());
    }
    std::expected<library::Database, library::OpenFailure> database =
        library::open_writer(folder->path, folder->named);
    if (!database) {
        return fail(err, database.error().message);
    }
    warn(err, *database);
    return analyze_tracks(*database, dir, *cache, request, out, err);
}

/// `search` (specs/search/spec.md requirements 14 to 16): a reader, so a
/// library that doesn't exist yet is empty and isn't created.
int search(const Folder& folder, const SearchFiles& request, std::ostream& out, std::ostream& err) {
    const std::expected<library::Database, library::OpenFailure> database =
        library::open_reader(folder.path, folder.named);
    if (!database) {
        return fail(err, database.error().message);
    }
    warn(err, *database);
    const std::expected<library::SearchResults, library::SearchFailure> found =
        library::search(*database, request.query, request.limit);
    if (!found) {
        return fail(err, found.error().message);
    }
    for (const library::File& file : found->files) {
        const auto tag = [&file](ipc::TagField field) {
            return one_line(std::span{file.tags}[static_cast<std::size_t>(field)]);
        };
        out << tag(ipc::TagField::Artist) << '\t' << tag(ipc::TagField::Title) << '\t'
            << tag(ipc::TagField::Album) << '\t' << tag(ipc::TagField::Genre) << '\t'
            << tag(ipc::TagField::Bpm) << '\t' << tag(ipc::TagField::Key) << '\t'
            << one_line(file.folder) << '/' << one_line(file.path) << '\n';
    }
    if (found->more) {
        err << std::format("ks-library: more than {0} files match; showing the first {0}\n",
                           request.limit);
    }
    return finish(out, err);
}

} // namespace

int run(const Invocation& invocation, std::ostream& out, std::ostream& err) {
    if (std::holds_alternative<Help>(invocation.request)) {
        out << usage();
        return finish(out, err);
    }
    if (const auto* read = std::get_if<ReadFiles>(&invocation.request); read != nullptr) {
        // Neither the library folder nor the database is opened.
        const std::filesystem::path dir =
            invocation.runtime_dir.value_or(ipc::default_runtime_directory_path());
        if (const std::optional<std::string> problem = check_absolute(dir); problem) {
            return fail(err, *problem);
        }
        return read_files(dir, *read, out, err);
    }
    if (const auto* analyze = std::get_if<AnalyzeFiles>(&invocation.request); analyze != nullptr) {
        // Neither the library folder nor the database is opened.
        const std::filesystem::path dir =
            invocation.runtime_dir.value_or(ipc::default_runtime_directory_path());
        if (const std::optional<std::string> problem = check_absolute(dir); problem) {
            return fail(err, *problem);
        }
        return analyze_files(dir, *analyze, out, err);
    }
    if (const auto* tracks = std::get_if<AnalyzeTracks>(&invocation.request); tracks != nullptr) {
        return analyze(invocation, *tracks, out, err);
    }
    const std::expected<Folder, std::string> folder = pick_folder(invocation);
    if (!folder) {
        return fail(err, folder.error());
    }
    if (const auto* folders = std::get_if<ScanFolders>(&invocation.request); folders != nullptr) {
        return scan(*folder, invocation, *folders, out, err);
    }
    if (const auto* add = std::get_if<FolderAdd>(&invocation.request); add != nullptr) {
        return folder_add(*folder, *add, out, err);
    }
    if (const auto* remove = std::get_if<FolderRemove>(&invocation.request); remove != nullptr) {
        return folder_remove(*folder, *remove, out, err);
    }
    if (const auto* list = std::get_if<FolderList>(&invocation.request); list != nullptr) {
        return folder_list(*folder, *list, out, err);
    }
    if (const auto* found = std::get_if<SearchFiles>(&invocation.request); found != nullptr) {
        return search(*folder, *found, out, err);
    }
    return fail(err, "no command");
}

int main_entry(int argc, const char* const* argv, std::ostream& out, std::ostream& err) {
    std::vector<std::string_view> args;
    if (argc > 1 && argv != nullptr) {
        const std::span<const char* const> all{argv, static_cast<std::size_t>(argc)};
        for (const char* arg : all.subspan(1)) {
            args.emplace_back(arg != nullptr ? std::string_view{arg} : std::string_view{});
        }
    }

    // A working directory that can't be read leaves relative paths relative,
    // and run() refuses them; absolute ones still work.
    std::error_code cwd_error;
    std::filesystem::path cwd = std::filesystem::current_path(cwd_error);
    if (cwd_error) {
        cwd.clear();
    }

    const std::expected<Invocation, std::string> invocation = parse(args, cwd);
    if (!invocation) {
        err << "ks-library: " << invocation.error() << " (see ks-library --help)\n";
        return kExitUsage;
    }
    return run(*invocation, out, err);
}

} // namespace ks::library_app
