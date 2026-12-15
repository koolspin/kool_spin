// SPDX-License-Identifier: GPL-3.0-or-later
// The analyzer's fuzz target (specs/analysis-job/spec.md requirement 31).
// Built only under the fuzz preset; "Analysis: the fuzz targets' checks" runs
// the same checks in every preset.

#include "analysis_checks.h"

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <span>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    if (!ks::analysis_job::test::analyzer_checks_hold(std::as_bytes(std::span{data, size}))) {
        std::abort();
    }
    return 0;
}
