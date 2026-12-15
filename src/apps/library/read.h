// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// Private to ks-library: `ks-library read` (specs/library-jobs/spec.md
/// requirements 18 to 21), and `ks-library analyze-file`
/// (specs/analysis-job/spec.md requirements 27 and 28).

#include <ks/library_app/options.h>

#include <filesystem>
#include <iosfwd>
#include <string>

namespace ks::ipc::msg {
struct FileRead;
struct Analysis;
} // namespace ks::ipc::msg

namespace ks::analysis {
struct Analysis;
} // namespace ks::analysis

namespace ks::library_app {

/// What `ks-library read` prints for the file given as `name`, in which the
/// worker found `read` (requirement 19).
[[nodiscard]] std::string describe(const std::string& name, const ipc::msg::FileRead& read);

/// Has the kool_spin in `runtime_dir` read `request`'s files, and prints what
/// it found to `out`, and what went wrong to `err`. Returns the exit status.
[[nodiscard]] int read_files(const std::filesystem::path& runtime_dir, const ReadFiles& request,
                             std::ostream& out, std::ostream& err);

/// What `ks-library analyze-file` prints for the file given as `name`, whose
/// analysis is `summary` and `found` (requirement 28): with every beat if
/// `beats`, and every waveform point if `waveform`.
[[nodiscard]] std::string describe_analysis(const std::string& name,
                                            const ipc::msg::Analysis& summary,
                                            const analysis::Analysis& found, bool beats,
                                            bool waveform);

/// Has the kool_spin in `runtime_dir` analyze `request`'s files, and prints
/// what it found to `out`, and what went wrong to `err`. Returns the exit
/// status.
[[nodiscard]] int analyze_files(const std::filesystem::path& runtime_dir,
                                const AnalyzeFiles& request, std::ostream& out, std::ostream& err);

} // namespace ks::library_app
