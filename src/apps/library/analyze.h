// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// Private to ks-library: `ks-library analyze` (specs/analysis-storage/spec.md
/// requirements 20 to 23).

#include <ks/library/database.h>
#include <ks/library_app/options.h>

#include <filesystem>
#include <iosfwd>

namespace ks::library_app {

/// Analyzes the tracks of `request`'s music folders in `database`, a
/// writer's, that need it, with the cache in `cache_folder`, which
/// prepare_cache_folder() accepted, having files analyzed by the kool_spin in
/// `runtime_dir` if any need analyzing. Prints every error and warning to
/// `err` as it happens, and the counts to `out` once it's over, unless no
/// track had candidates. Returns the exit status.
[[nodiscard]] int analyze_tracks(library::Database& database,
                                 const std::filesystem::path& runtime_dir,
                                 const std::filesystem::path& cache_folder,
                                 const AnalyzeTracks& request, std::ostream& out,
                                 std::ostream& err);

} // namespace ks::library_app
