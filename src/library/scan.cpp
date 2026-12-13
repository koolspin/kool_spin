// SPDX-License-Identifier: GPL-3.0-or-later
#include <ks/library/scan.h>

#include <expected>
#include <string>

namespace ks::library {

// A stub until the build loop writes the scanner (specs/scanner/spec.md).

std::expected<ScanReport, ScanFailure> scan(Database& /*database*/, const ScanOptions& /*options*/,
                                            const Connect& /*connect*/) {
    return std::unexpected{ScanFailure{.error = ScanError::Database, .message = "not built yet"}};
}

std::string describe(const FolderReport& /*report*/) {
    return {};
}

} // namespace ks::library
