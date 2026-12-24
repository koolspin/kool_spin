// SPDX-License-Identifier: GPL-3.0-or-later
// Acceptance tests for specs/pipewire-default/spec.md: falling back from a
// libpipewire that can't be used (requirement 2). A program of its own: see
// CMakeLists.txt.

#include <ks/engine/miniaudio_backend.h>
#include <ks/engine/system_backend.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <dlfcn.h>

using Catch::Matchers::ContainsSubstring;
using ks::engine::create_system_source;
using ks::engine::list_system_devices;
using ks::engine::MiniaudioBackends;

TEST_CASE("System backend: falling back from an unusable library", "[pipewire-default]") {
    // Never closed: the backend is to find it already loaded.
    REQUIRE(::dlopen(KS_FAKE_PIPEWIRE, RTLD_NOW | RTLD_LOCAL) != nullptr);

    const auto listed = list_system_devices(MiniaudioBackends::Null);
    REQUIRE(listed.has_value());
    CHECK(listed->choice.backend == "Null");
    CHECK_THAT(listed->choice.why_not_pipewire, ContainsSubstring("0.3.85"));
    CHECK(listed->devices.size() == 1);

    const auto created = create_system_source({.device = 0, .fallback = MiniaudioBackends::Null});
    REQUIRE(created.has_value());
    CHECK(created->choice == listed->choice);
    CHECK(created->source->available());
}
