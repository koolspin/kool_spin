// SPDX-License-Identifier: GPL-3.0-or-later
#include <ks/library/files.h>

#include <expected>
#include <string>

namespace ks::library {

// A stub until the build loop writes the scanner (specs/scanner/spec.md).

std::expected<Listing, std::string> list_files(const Database& /*database*/) {
    return std::unexpected{std::string{"not built yet"}};
}

} // namespace ks::library
