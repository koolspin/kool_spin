// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// Private to ks-library: `ks-library read` (specs/library-jobs/spec.md
/// requirements 18 to 21).

#include <ks/library_app/options.h>

#include <filesystem>
#include <iosfwd>
#include <string>

namespace ks::ipc::msg {
struct FileRead;
} // namespace ks::ipc::msg

namespace ks::library_app {

/// What `ks-library read` prints for the file given as `name`, in which the
/// worker found `read` (requirement 19).
[[nodiscard]] std::string describe(const std::string& name, const ipc::msg::FileRead& read);

/// Has the kool_spin in `runtime_dir` read `request`'s files, and prints what
/// it found to `out`, and what went wrong to `err`. Returns the exit status.
[[nodiscard]] int read_files(const std::filesystem::path& runtime_dir, const ReadFiles& request,
                             std::ostream& out, std::ostream& err);

} // namespace ks::library_app
