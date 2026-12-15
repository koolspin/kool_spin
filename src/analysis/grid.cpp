// SPDX-License-Identifier: GPL-3.0-or-later
#include <ks/analysis/grid.h>

namespace ks::analysis {

// Stubs until specs/analysis-job/spec.md's tests are approved.

// NOLINTNEXTLINE(readability-convert-member-functions-to-static): a stub
bool BpmRange::valid() const noexcept {
    return false;
}

Grid fold(Grid grid, BpmRange /*range*/) noexcept {
    return grid;
}

} // namespace ks::analysis
