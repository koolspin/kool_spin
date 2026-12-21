// SPDX-License-Identifier: GPL-3.0-or-later
// The tempo's and the grid's fuzz target (specs/bpm-tuning/spec.md requirement
// 5). Built only under the fuzz preset; "Tempo: the fuzz target's checks" runs
// the same checks in every preset.

#include "tempo_checks.h"

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <span>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    if (!ks::analysis::test::tempo_checks_hold(std::as_bytes(std::span{data, size}))) {
        std::abort();
    }
    return 0;
}
