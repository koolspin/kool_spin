// SPDX-License-Identifier: GPL-3.0-or-later
#include <ks/analysis/grid.h>

#include <cmath>

namespace ks::analysis {

bool BpmRange::valid() const noexcept {
    // Written so that NaN fails.
    return low > 0.0 && std::isfinite(low) && std::isfinite(high) && high >= 2.0 * low;
}

Grid fold(Grid grid, BpmRange range) noexcept {
    // Doubling a BPM below `low` can't take it above `high`, and halving one
    // above `high` can't take it below `low`, since `high` >= 2 * `low`.
    while (grid.bpm < range.low) {
        grid.bpm *= 2.0;
    }
    while (grid.bpm > range.high) {
        grid.bpm /= 2.0;
    }
    return grid;
}

} // namespace ks::analysis
