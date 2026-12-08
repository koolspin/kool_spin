// SPDX-License-Identifier: GPL-3.0-or-later
// The tag reader's fuzz target (specs/read-job/spec.md requirement 20). Built
// only under the fuzz preset; "Tags: text is made safe" runs the same checks
// on the seed corpus in every preset.
//
// The first byte of the input chooses the TagLib file type; the rest is the
// file.

#include "tag_reader_checks.h"

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <span>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    if (!ks::read_job::test::tag_reader_checks_hold(std::as_bytes(std::span{data, size}))) {
        std::abort();
    }
    return 0;
}
