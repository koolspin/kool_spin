// SPDX-License-Identifier: GPL-3.0-or-later
// Acceptance tests for specs/pipewire-backend/spec.md: playing through a sink
// (requirements 7 and 9 to 12). Under the rtsan preset, RealtimeSanitizer
// checks the process callback and the PipeWire functions it calls
// (requirements 14 and 15).

#include <ks/engine/audio_backend.h>
#include <ks/engine/pipewire_backend.h>
#include <ks/engine/render_core.h>

#include "pipewire_support.h"
#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {

using ks::engine::AudioBackend;
using ks::engine::DriverId;
using ks::engine::PipeWireDeviceSource;
using ks::engine::PipeWireSourceConfig;
using ks::engine::RenderCore;
using ks::pipewire::test::error_text;
using ks::pipewire::test::eventually;
using ks::pipewire::test::has_levels;
using ks::pipewire::test::kHang;
using ks::pipewire::test::LevelsGraph;
using ks::pipewire::test::Milliseconds;
using ks::pipewire::test::PrivatePipeWire;
using ks::pipewire::test::Process;
using ks::pipewire::test::Recorder;
using ks::pipewire::test::SinkSpec;
using ks::pipewire::test::write_levels;

constexpr DriverId kDriver{7};
constexpr auto kSinkName = "ks-sink";

SinkSpec four_channels(std::string positions = "FL FR RL RR") {
    return {.name = kSinkName, .description = "Sink", .positions = std::move(positions)};
}

std::unique_ptr<PipeWireDeviceSource> source_of(PipeWireSourceConfig config = {}) {
    config.node_name = kSinkName;
    auto created = PipeWireDeviceSource::create(config);
    CAPTURE(error_text(created));
    REQUIRE(created.has_value());
    return std::move(*created);
}

std::unique_ptr<AudioBackend> open(PipeWireDeviceSource& source, RenderCore& core) {
    REQUIRE(eventually([&] { return source.available(); }, kHang));
    auto opened = source.open(core, kDriver);
    CAPTURE(error_text(opened));
    REQUIRE(opened.has_value());
    return std::move(*opened);
}

/// Starts `backend`, and waits until it has rendered.
void play(AudioBackend& backend, const RenderCore& core) {
    const std::uint64_t before = core.frames_rendered();
    const auto started = backend.start();
    CAPTURE(error_text(started));
    REQUIRE(started.has_value());
    REQUIRE(eventually([&] { return core.frames_rendered() > before; }, kHang));
}

} // namespace

TEST_CASE("PipeWire: engine output n is device output n", "[pipewire-backend]") {
    PrivatePipeWire pipewire;
    LevelsGraph graph;
    RenderCore core{graph};
    core.activate(kDriver);

    SECTION("by position") {
        pipewire.add_sink(four_channels());
        const auto source = source_of();
        const auto backend = open(*source, core);
        CHECK(backend->info().channels == 4);
        play(*backend, core);
        Recorder recorder{pipewire, kSinkName, "FL FR RL RR"};
        REQUIRE(recorder.record_for(Milliseconds{200}));
        const std::vector<float> peaks = recorder.stop();
        CAPTURE(peaks);
        CHECK(has_levels(peaks));
    }

    SECTION("on a sink whose channels only have numbers") {
        pipewire.add_sink(four_channels("AUX0 AUX1 AUX2 AUX3"));
        const auto source = source_of();
        const auto backend = open(*source, core);
        CHECK(backend->info().channels == 4);
        play(*backend, core);
        Recorder recorder{pipewire, kSinkName, "AUX0 AUX1 AUX2 AUX3"};
        REQUIRE(recorder.record_for(Milliseconds{200}));
        const std::vector<float> peaks = recorder.stop();
        CAPTURE(peaks);
        CHECK(has_levels(peaks));
    }

    SECTION("with fewer channels than the sink, its others stay silent") {
        pipewire.add_sink(four_channels());
        const auto source = source_of({.channels = 2});
        const auto backend = open(*source, core);
        CHECK(backend->info().channels == 2);
        play(*backend, core);
        Recorder recorder{pipewire, kSinkName, "FL FR RL RR"};
        REQUIRE(recorder.record_for(Milliseconds{200}));
        const std::vector<float> peaks = recorder.stop();
        CAPTURE(peaks);
        REQUIRE(peaks.size() == 4);
        CHECK(has_levels(std::span{peaks}.first(2)));
        CHECK(peaks.at(2) == 0.0F);
        CHECK(peaks.at(3) == 0.0F);
    }

    SECTION("at the engine's level, whatever volume the desktop saves or sets") {
        pipewire.add_sink(four_channels());
        const auto recorded = [&] {
            Recorder recorder{pipewire, kSinkName, "FL FR RL RR"};
            REQUIRE(recorder.record_for(Milliseconds{200}));
            return recorder.stop();
        };
        // Another player with our role, by which WirePlumber saves volumes.
        const std::filesystem::path wav = pipewire.dir() / "levels.wav";
        write_levels(wav);
        {
            const Process player = PrivatePipeWire::launch(
                "pw-play", {"--target", kSinkName, "--media-role", "Music", wav.string()},
                pipewire.dir() / "pw-play.log");
            REQUIRE(eventually([&] { return pipewire.graph_rate(kSinkName).has_value(); }, kHang));
            const std::string id = pipewire.node_id("pw-play").value_or("");
            REQUIRE(pipewire.run("wpctl", {"set-volume", id, "0.25"}).status == 0);
            // Heard: its volume did change.
            CHECK_FALSE(has_levels(recorded()));
        }
        REQUIRE(eventually([&] { return !pipewire.node_id("pw-play").has_value(); }, kHang));

        const auto source = source_of();
        const auto backend = open(*source, core);
        play(*backend, core);
        const std::vector<float> after_saved = recorded();
        CAPTURE(after_saved);
        CHECK(has_levels(after_saved));

        const std::string stream = pipewire.node_id("kool_spin").value_or("");
        REQUIRE(pipewire.run("wpctl", {"set-volume", stream, "0.25"}).status == 0);
        const std::vector<float> turned_down = recorded();
        CAPTURE(turned_down);
        CHECK(has_levels(turned_down));

        REQUIRE(pipewire.run("wpctl", {"set-mute", stream, "1"}).status == 0);
        const std::vector<float> muted = recorded();
        CAPTURE(muted);
        CHECK(has_levels(muted));
    }
}

TEST_CASE("PipeWire: the graph runs at our rate", "[pipewire-backend]") {
    // The daemon's rate is 48 kHz, and it allows no other.
    PrivatePipeWire pipewire;
    pipewire.add_sink(four_channels());
    LevelsGraph graph;
    RenderCore core{graph};
    core.activate(kDriver);
    const auto source = source_of();
    const auto backend = open(*source, core);

    const ks::engine::StreamInfo& info = backend->info();
    CHECK(info.backend == "PipeWire");
    CHECK(info.device == "Sink");
    CHECK(info.sample_rate == 44'100);
    CHECK(info.period_frames == 128);
    CHECK(info.periods == 0);
    CHECK(info.output_latency == std::chrono::nanoseconds{0});

    play(*backend, core);
    std::optional<std::uint32_t> rate;
    CHECK(eventually(
        [&] {
            rate = pipewire.graph_rate(kSinkName);
            return rate == 44'100U;
        },
        kHang));
    CAPTURE(rate.value_or(0));
    CHECK_FALSE(backend->lost());
}

TEST_CASE("PipeWire: stopping isn't a loss", "[pipewire-backend]") {
    PrivatePipeWire pipewire;
    pipewire.add_sink(four_channels());
    LevelsGraph graph;
    RenderCore core{graph};
    core.activate(kDriver);
    const auto source = source_of();
    const auto backend = open(*source, core);

    // Opened, not started.
    std::this_thread::sleep_for(Milliseconds{100});
    CHECK(backend->callbacks() == 0);
    CHECK_FALSE(backend->lost());

    play(*backend, core);
    CHECK(backend->render_thread().has_value());
    CHECK_FALSE(backend->lost());

    // Nothing renders once stop() has returned.
    backend->stop();
    const std::uint64_t stopped_at = core.frames_rendered();
    std::this_thread::sleep_for(Milliseconds{100});
    CHECK(core.frames_rendered() == stopped_at);
    CHECK_FALSE(backend->lost());

    play(*backend, core);
    CHECK_FALSE(backend->lost());
    backend->stop();
    CHECK_FALSE(backend->lost());
}

TEST_CASE("PipeWire source: a second stream has the first one's format", "[pipewire-backend]") {
    PrivatePipeWire pipewire;
    pipewire.add_sink(
        {.name = kSinkName, .description = "Sink", .positions = "FL FR", .rate = 48'000});
    LevelsGraph graph;
    RenderCore core{graph};
    core.activate(kDriver);
    const auto source = source_of();
    {
        const auto first = open(*source, core);
        CHECK(first->info().sample_rate == 48'000);
        CHECK(first->info().channels == 2);
    }
    // The sink returns with more channels, and any rate.
    pipewire.remove_sink(kSinkName);
    REQUIRE(eventually([&] { return !source->available(); }, kHang));
    pipewire.add_sink(four_channels());
    const auto second = open(*source, core);
    CHECK(second->info().sample_rate == 48'000);
    CHECK(second->info().channels == 2);
}

TEST_CASE("PipeWire source: a stream outlives its source", "[pipewire-backend]") {
    PrivatePipeWire pipewire;
    pipewire.add_sink(four_channels());
    LevelsGraph graph;
    RenderCore core{graph};
    core.activate(kDriver);
    auto source = source_of();
    const auto backend = open(*source, core);
    source.reset();
    play(*backend, core);
    CHECK_FALSE(backend->lost());
}
