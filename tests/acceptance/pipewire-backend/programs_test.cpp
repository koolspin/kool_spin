// SPDX-License-Identifier: GPL-3.0-or-later
// Acceptance tests for specs/pipewire-backend/spec.md: --backend pipewire in
// ks-engine, under kool_spin, and in ks-harness (requirements 2 and 17).

#include "kool_spin_support.h"
#include "pipewire_support.h"
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <string>

namespace {

using Catch::Matchers::ContainsSubstring;
using ks::pipewire::test::eventually;
using ks::pipewire::test::kHang;
using ks::pipewire::test::KoolSpin;
using ks::pipewire::test::PrivatePipeWire;
using ks::pipewire::test::Ran;

void add_sinks(PrivatePipeWire& pipewire) {
    // Device 1 in order of name, though it's created first.
    pipewire.add_sink({.name = "ks-b", .description = "Sink B", .positions = "FL FR RL RR"});
    pipewire.add_sink({.name = "ks-a", .description = "Sink A", .positions = "FL FR"});
}

} // namespace

TEST_CASE("PipeWire: ks-engine --backend pipewire", "[pipewire-backend]") {
    PrivatePipeWire pipewire;
    add_sinks(pipewire);

    SECTION("plays on the device it's given") {
        const KoolSpin kool_spin{pipewire.dir() / "ks", {"--backend", "pipewire", "--device", "1"}};
        const bool plays = eventually(
            [&] {
                return kool_spin.log().contains(
                    "output playing on a device at 44100 Hz, 4 channels");
            },
            kHang);
        CAPTURE(kool_spin.log());
        REQUIRE(plays);
        CHECK(pipewire.node_id("kool_spin").has_value());
        CHECK(eventually([&] { return pipewire.graph_rate("ks-b") == 44'100U; }, kHang));
        CHECK_FALSE(pipewire.graph_rate("ks-a").has_value());
    }

    SECTION("isn't linked to libpipewire: another backend doesn't load it") {
        const KoolSpin kool_spin{pipewire.dir() / "ks", {"--backend", "null"}};
        const bool plays = eventually(
            [&] { return kool_spin.log().contains("output playing on a device"); }, kHang);
        CAPTURE(kool_spin.log());
        REQUIRE(plays);
        const std::string maps = kool_spin.engine_maps();
        REQUIRE_THAT(maps, ContainsSubstring("ks-engine"));
        CHECK_FALSE(maps.contains("libpipewire"));
    }
}

TEST_CASE("PipeWire: ks-harness --list-devices", "[pipewire-backend]") {
    PrivatePipeWire pipewire;
    add_sinks(pipewire);
    pipewire.set_default("ks-b");
    const Ran listed = pipewire.run(KS_HARNESS_PATH, {"--list-devices", "--backend", "pipewire"});
    CHECK(listed.status == 0);
    CHECK(listed.output == "Output devices on PipeWire:\n"
                           "  0: Sink A\n"
                           "  1: Sink B (default)\n");
}
