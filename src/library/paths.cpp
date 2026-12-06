// SPDX-License-Identifier: GPL-3.0-or-later
// Stubs until the build loop implements specs/library-core/spec.md: there is
// never a path.

#include <ks/library/paths.h>

#include <filesystem>
#include <optional>
#include <string_view>

namespace ks::library {

std::optional<std::filesystem::path>
library_directory_path(std::optional<std::string_view> /*home*/,
                       std::optional<std::string_view> /*xdg_data_home*/,
                       std::optional<std::string_view> /*account_home*/) {
    return std::nullopt;
}

std::optional<std::filesystem::path> default_library_directory_path() {
    return std::nullopt;
}

} // namespace ks::library
