// SPDX-License-Identifier: GPL-3.0-or-later
// Stubs until the build loop implements specs/library-core/spec.md: every
// command line is a usage error.

#include <ks/library_app/options.h>

#include <expected>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>

namespace ks::library_app {

std::expected<Invocation, std::string> parse(std::span<const std::string_view> /*args*/,
                                             const std::filesystem::path& /*cwd*/) {
    return std::unexpected{std::string{"not built yet"}};
}

std::string usage() {
    return {};
}

} // namespace ks::library_app
