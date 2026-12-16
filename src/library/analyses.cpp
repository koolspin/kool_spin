// SPDX-License-Identifier: GPL-3.0-or-later
// Listing the analyses (specs/analysis-storage/spec.md requirement 27).
// A stub: the build loop writes it.

#include <ks/library/analyses.h>

#include <expected>
#include <string>
#include <vector>

namespace ks::library {

std::expected<std::vector<StoredAnalysis>, std::string>
list_analyses(const Database& /*database*/) {
    return std::unexpected{std::string{"not built yet"}};
}

} // namespace ks::library
