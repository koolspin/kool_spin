// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// Private to ks-library: `ks-library scan` (specs/scanner/spec.md
/// requirements 23 and 25 to 27).

#include <ks/library/database.h>
#include <ks/library_app/options.h>

#include <filesystem>
#include <iosfwd>

namespace ks::library_app {

/// Scans `request`'s music folders in `database`, a writer's, having files
/// read by the kool_spin in `runtime_dir` if any need reading. Prints each
/// folder's line to `out` once it's over, and every error and warning to
/// `err` as it happens. Returns the exit status.
[[nodiscard]] int scan_folders(library::Database& database,
                               const std::filesystem::path& runtime_dir, const ScanFolders& request,
                               std::ostream& out, std::ostream& err);

} // namespace ks::library_app
