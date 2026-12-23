// SPDX-License-Identifier: GPL-3.0-or-later
// Acceptance tests for specs/pipewire-backend/spec.md: libraries the backend
// can't use (requirement 2).

#include <ks/engine/audio_backend.h>

#include "pipewire_library.h"
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <expected>
#include <string>

using Catch::Matchers::ContainsSubstring;
using ks::engine::BackendError;
using ks::engine::check_pipewire_library;

TEST_CASE("PipeWire: a library we can't use", "[pipewire-backend]") {
    SECTION("one that isn't there") {
        const auto checked = check_pipewire_library("libks-no-such-pipewire.so.0");
        REQUIRE_FALSE(checked.has_value());
        CHECK(checked.error().kind == BackendError::Kind::NoBackend);
        CHECK_THAT(checked.error().message, ContainsSubstring("libks-no-such-pipewire.so.0"));
    }

    SECTION("one older than 1.0") {
        const auto checked = check_pipewire_library(KS_FAKE_PIPEWIRE_OLD);
        REQUIRE_FALSE(checked.has_value());
        CHECK(checked.error().kind == BackendError::Kind::NoBackend);
        CHECK_THAT(checked.error().message, ContainsSubstring("0.3.85"));
    }

    SECTION("one without a function we need") {
        const auto checked = check_pipewire_library(KS_FAKE_PIPEWIRE_INCOMPLETE);
        REQUIRE_FALSE(checked.has_value());
        CHECK(checked.error().kind == BackendError::Kind::NoBackend);
        CHECK_THAT(checked.error().message, ContainsSubstring("pw_"));
    }
}
