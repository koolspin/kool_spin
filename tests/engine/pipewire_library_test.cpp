// SPDX-License-Identifier: GPL-3.0-or-later
// Which of PipeWire's configurations loads its real-time module
// (specs/pipewire-default/spec.md requirement 7).
#include "pipewire_library.h"

#include <catch2/catch_test_macros.hpp>

#include <string_view>

using ks::engine::pipewire_client_config;

TEST_CASE("PipeWire's client configuration depends on its version", "[engine][pipewire]") {
    for (const std::string_view version : {"1.0.5", "1.2.7", "1.3.83", "1", "1.", "unknown"}) {
        CAPTURE(version);
        CHECK(std::string_view{pipewire_client_config(version)} == "client-rt.conf");
    }
    for (const std::string_view version : {"1.4.0", "1.4.9", "1.10.1", "1.4", "2.0.0", "2"}) {
        CAPTURE(version);
        CHECK(std::string_view{pipewire_client_config(version)} == "client.conf");
    }
}
