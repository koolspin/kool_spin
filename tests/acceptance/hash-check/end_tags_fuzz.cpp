// SPDX-License-Identifier: GPL-3.0-or-later
// ks_end_tags_fuzz (specs/hash-check/spec.md requirement 19). Built only under
// the fuzz preset; fuzz_checks.h's checks also run in ordinary tests.

#include "fuzz_checks.h"

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <span>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    if (!ks::hash_check::test::end_tags_checks_hold(std::as_bytes(std::span{data, size}))) {
        std::abort();
    }
    return 0;
}
