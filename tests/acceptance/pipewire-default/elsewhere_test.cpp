// SPDX-License-Identifier: GPL-3.0-or-later
// Acceptance tests for specs/pipewire-default/spec.md: on systems other than
// Linux, the default backend is miniaudio's choice (requirement 1).

#include <ks/engine/miniaudio_backend.h>
#include <ks/engine/system_backend.h>

#include <catch2/catch_test_macros.hpp>

using ks::engine::create_system_source;
using ks::engine::fallback_warning;
using ks::engine::list_system_devices;
using ks::engine::MiniaudioBackends;

TEST_CASE("System backend: elsewhere", "[pipewire-default]") {
    const auto listed = list_system_devices(MiniaudioBackends::Null);
    REQUIRE(listed.has_value());
    CHECK(listed->choice.backend == "Null");
    CHECK(listed->choice.why_not_pipewire.empty());
    CHECK(listed->devices.size() == 1);

    const auto created = create_system_source({.fallback = MiniaudioBackends::Null});
    REQUIRE(created.has_value());
    CHECK(created->choice == listed->choice);
    CHECK(created->source->available());
    CHECK(fallback_warning(created->choice).empty());
}
