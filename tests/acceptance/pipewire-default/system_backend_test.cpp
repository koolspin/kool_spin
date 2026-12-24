// SPDX-License-Identifier: GPL-3.0-or-later
// Acceptance tests for specs/pipewire-default/spec.md: which backend the
// default is on Linux, and what happens when PipeWire goes later
// (requirements 1 to 5). The fallback is miniaudio's null backend.

#include <ks/engine/system_backend.h>

#include <ks/engine/audio_backend.h>
#include <ks/engine/miniaudio_backend.h>
#include <ks/engine/output_controller.h>
#include <ks/engine/render_core.h>

#include "pipewire_support.h"
#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <string>
#include <vector>

namespace {

using ks::engine::BackendError;
using ks::engine::create_system_source;
using ks::engine::fallback_warning;
using ks::engine::kDefaultDriver;
using ks::engine::list_system_devices;
using ks::engine::MiniaudioBackends;
using ks::engine::OutputConfig;
using ks::engine::OutputController;
using ks::engine::OutputState;
using ks::engine::RenderCore;
using ks::engine::SystemChoice;
using ks::engine::SystemDevice;
using ks::pipewire::test::error_text;
using ks::pipewire::test::eventually;
using ks::pipewire::test::kHang;
using ks::pipewire::test::LevelsGraph;
using ks::pipewire::test::PrivatePipeWire;

const SystemChoice kPipeWire{.backend = "PipeWire", .why_not_pipewire = {}};

void add_sinks(PrivatePipeWire& pipewire) {
    // Device 1 in order of name, though it's created first.
    pipewire.add_sink({.name = "ks-b", .description = "Sink B", .positions = "FL FR RL RR"});
    pipewire.add_sink({.name = "ks-a", .description = "Sink A", .positions = "FL FR"});
}

/// Listing and creating both chose the null backend, with a reason.
void check_falls_back() {
    const auto listed = list_system_devices(MiniaudioBackends::Null);
    CAPTURE(error_text(listed));
    REQUIRE(listed.has_value());
    CHECK(listed->choice.backend == "Null");
    CHECK_FALSE(listed->choice.why_not_pipewire.empty());
    CHECK(listed->devices.size() == 1);
    CHECK(fallback_warning(listed->choice) ==
          "PipeWire can't be used (" + listed->choice.why_not_pipewire + "): playing through Null");

    const auto created = create_system_source({.device = 0, .fallback = MiniaudioBackends::Null});
    CAPTURE(error_text(created));
    REQUIRE(created.has_value());
    CHECK(created->choice == listed->choice);
    LevelsGraph graph;
    RenderCore core{graph};
    const auto opened = created->source->open(core, kDefaultDriver);
    CAPTURE(error_text(opened));
    REQUIRE(opened.has_value());
    CHECK((*opened)->info().backend == "Null");

    // A number that only the fallback could refuse.
    const auto unlisted = create_system_source({.device = 1, .fallback = MiniaudioBackends::Null});
    REQUIRE_FALSE(unlisted.has_value());
    CHECK(unlisted.error().kind == BackendError::Kind::UnknownDevice);
}

} // namespace

TEST_CASE("System backend: PipeWire comes first", "[pipewire-default]") {
    PrivatePipeWire pipewire;
    add_sinks(pipewire);
    pipewire.set_default("ks-b");

    const auto listed = list_system_devices(MiniaudioBackends::Null);
    CAPTURE(error_text(listed));
    REQUIRE(listed.has_value());
    CHECK(listed->choice == kPipeWire);
    CHECK(fallback_warning(listed->choice).empty());
    CHECK(listed->devices == std::vector<SystemDevice>{{.name = "Sink A", .is_default = false},
                                                       {.name = "Sink B", .is_default = true}});

    // Device 0, which isn't the default, and in the format asked for.
    const auto created = create_system_source({.device = 0,
                                               .channels = 2,
                                               .sample_rate = 48'000,
                                               .period_frames = 256,
                                               .fallback = MiniaudioBackends::Null});
    CAPTURE(error_text(created));
    REQUIRE(created.has_value());
    CHECK(created->choice == kPipeWire);
    LevelsGraph graph;
    RenderCore core{graph};
    const auto opened = created->source->open(core, kDefaultDriver);
    CAPTURE(error_text(opened));
    REQUIRE(opened.has_value());
    CHECK((*opened)->info().backend == "PipeWire");
    CHECK((*opened)->info().device == "Sink A");
    CHECK((*opened)->info().channels == 2);
    CHECK((*opened)->info().sample_rate == 48'000);
    CHECK((*opened)->info().period_frames == 256);

    // With no number, the default device.
    const auto by_default = create_system_source({.fallback = MiniaudioBackends::Null});
    CAPTURE(error_text(by_default));
    REQUIRE(by_default.has_value());
    const auto opened_default = by_default->source->open(core, kDefaultDriver);
    CAPTURE(error_text(opened_default));
    REQUIRE(opened_default.has_value());
    CHECK((*opened_default)->info().device == "Sink B");
}

TEST_CASE("System backend: falling back", "[pipewire-default]") {
    PrivatePipeWire pipewire;

    SECTION("with no sinks") {
        check_falls_back();
    }

    SECTION("with no daemon") {
        pipewire.kill();
        check_falls_back();
    }
}

TEST_CASE("System backend: failures that don't fall back", "[pipewire-default]") {
    PrivatePipeWire pipewire;
    add_sinks(pipewire);

    SECTION("a daemon that doesn't answer") {
        pipewire.freeze();
        const auto listed = list_system_devices(MiniaudioBackends::Null);
        const auto created = create_system_source({.fallback = MiniaudioBackends::Null});
        pipewire.thaw();
        REQUIRE_FALSE(listed.has_value());
        CHECK(listed.error().kind == BackendError::Kind::OpenFailed);
        REQUIRE_FALSE(created.has_value());
        CHECK(created.error().kind == BackendError::Kind::OpenFailed);
    }

    SECTION("a device number that isn't listed") {
        const auto created =
            create_system_source({.device = 2, .fallback = MiniaudioBackends::Null});
        REQUIRE_FALSE(created.has_value());
        CHECK(created.error().kind == BackendError::Kind::UnknownDevice);
        CHECK(created.error().message == "device 2 isn't listed; the backend lists 2");
    }
}

TEST_CASE("System backend: PipeWire restarts", "[pipewire-default]") {
    PrivatePipeWire pipewire;
    add_sinks(pipewire);
    const auto created = create_system_source({.device = 1, .fallback = MiniaudioBackends::Null});
    CAPTURE(error_text(created));
    REQUIRE(created.has_value());

    LevelsGraph graph;
    RenderCore core{graph};
    OutputController controller{core, *created->source, OutputConfig{}};
    const auto reaches = [&](OutputState state) {
        return eventually(
            [&] {
                controller.poll();
                return controller.state() == state;
            },
            kHang);
    };
    controller.start();
    REQUIRE(reaches(OutputState::Playing));

    pipewire.kill();
    REQUIRE(reaches(OutputState::Freewheeling));
    pipewire.start();
    add_sinks(pipewire);
    REQUIRE(reaches(OutputState::Playing));

    // Through PipeWire, on the same sink.
    CHECK(eventually(
        [&] {
            controller.poll();
            return pipewire.graph_rate("ks-b") == 44'100U;
        },
        kHang));
}
