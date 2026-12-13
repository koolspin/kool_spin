// SPDX-License-Identifier: GPL-3.0-or-later
// Guardrail: proves that a [hardware] test skips itself unless
// tools/hardware.sh runs it, and runs when it does (docs/process.md, "Timing:
// CI and the hardware tier"). The test below fails whenever it gets past the
// gate, so tests/CMakeLists.txt expects a skip without KS_HARDWARE, and this
// failure with KS_HARDWARE=1.

#include "hardware.h"
#include <catch2/catch_test_macros.hpp>

TEST_CASE("Guardrail: a hardware test", "[hardware]") {
    ks::test::hardware_test_only();
    FAIL("past the hardware gate");
}
