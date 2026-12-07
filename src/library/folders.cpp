// SPDX-License-Identifier: GPL-3.0-or-later
// Stubs until the build loop implements specs/library-core/spec.md: every
// operation fails.

#include <ks/library/folders.h>

#include <chrono>
#include <expected>
#include <filesystem>
#include <string>
#include <vector>

namespace ks::library {

namespace {

FolderFailure not_built() {
    return FolderFailure{.error = FolderError::Database, .message = "not built yet"};
}

} // namespace

std::expected<Added, FolderFailure>
add_music_folder(Database& /*database*/, const std::filesystem::path& /*path*/,
                 std::chrono::system_clock::time_point /*now*/) {
    return std::unexpected{not_built()};
}

std::expected<std::string, FolderFailure>
remove_music_folder(Database& /*database*/, const std::filesystem::path& /*path*/) {
    return std::unexpected{not_built()};
}

std::expected<std::vector<MusicFolder>, FolderFailure> music_folders(const Database& /*database*/) {
    return std::unexpected{not_built()};
}

} // namespace ks::library
