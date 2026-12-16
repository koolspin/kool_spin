// SPDX-License-Identifier: GPL-3.0-or-later
// Analyzing the library (specs/analysis-storage/spec.md requirements 10 to
// 24). Stubs: the build loop writes them.

#include <ks/library/analyze.h>

#include <expected>
#include <filesystem>
#include <string>

namespace ks::library {

std::expected<AnalyzeReport, AnalyzeFailure> analyze(Database& /*database*/,
                                                     const std::filesystem::path& /*cache_folder*/,
                                                     const AnalyzeOptions& /*options*/,
                                                     const ConnectAnalyst& /*connect*/) {
    return std::unexpected{
        AnalyzeFailure{.error = AnalyzeError::Database, .message = "not built yet"}};
}

std::string describe(const AnalyzeCounts& /*counts*/) {
    return {};
}

} // namespace ks::library
