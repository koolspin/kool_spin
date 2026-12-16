// SPDX-License-Identifier: GPL-3.0-or-later
// The analysis cache's fuzz target (specs/analysis-storage/spec.md
// requirement 31): check_cache_file() and read_cache_file() on a file whose
// bytes, and what it's expected to match, come from the input. Built only
// under the fuzz preset; "Analysis storage: the fuzz target's checks" runs the
// same checks in every preset.

#include "cache_checks.h"

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <span>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    if (!ks::analysis_storage::test::cache_checks_hold(std::as_bytes(std::span{data, size}))) {
        std::abort();
    }
    return 0;
}
