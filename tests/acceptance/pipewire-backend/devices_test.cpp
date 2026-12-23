// SPDX-License-Identifier: GPL-3.0-or-later
// Acceptance tests for specs/pipewire-backend/spec.md: listing PipeWire's
// sinks, and resolving the one to play through (requirements 3 and 4); and
// that the private daemon the other tests use does what they rely on.

#include <ks/engine/audio_backend.h>
#include <ks/engine/pipewire_backend.h>
#include <ks/engine/render_core.h>

#include "pipewire_support.h"
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <bit>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <fstream>
#include <ios>
#include <memory>
#include <string>
#include <vector>

namespace {

using ks::engine::BackendError;
using ks::engine::kDefaultDriver;
using ks::engine::list_pipewire_devices;
using ks::engine::PipeWireDevice;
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
using Listed = std::expected<std::vector<PipeWireDevice>, BackendError>;
using Created = std::expected<std::unique_ptr<PipeWireDeviceSource>, BackendError>;
using Names = std::vector<std::string>;

const SinkSpec& stereo() {
    static const SinkSpec kSink{
        .name = "ks-a-stereo", .description = "Stereo sink", .positions = "FL FR", .rate = 48'000};
    return kSink;
}

const SinkSpec& surround() {
    static const SinkSpec kSink{
        .name = "ks-b-surround", .description = "Surround sink", .positions = "FL FR RL RR"};
    return kSink;
}

/// Writes 60 s of LevelsGraph's levels, on 4 channels, as a 32-bit float WAV
/// file at 48 kHz, the private daemon's rate.
void write_levels(const std::filesystem::path& path) {
    constexpr std::uint32_t kChannels = 4;
    constexpr std::uint32_t kRate = 48'000;
    constexpr std::uint32_t kFrames = kRate * 60;
    constexpr std::uint32_t kFrameBytes = kChannels * std::uint32_t{sizeof(float)};
    constexpr std::uint32_t kBytes = kFrames * kFrameBytes;
    std::ofstream file{path, std::ios::binary};
    const auto put = [&file](auto value) {
        const auto bytes = std::bit_cast<std::array<char, sizeof(value)>>(value);
        file.write(bytes.data(), bytes.size());
    };
    file << "RIFF";
    put(std::uint32_t{36 + kBytes});
    file << "WAVEfmt ";
    put(std::uint32_t{16});
    put(std::uint16_t{3}); // IEEE float
    put(std::uint16_t{kChannels});
    put(kRate);
    put(std::uint32_t{kRate * kFrameBytes});
    put(std::uint16_t{kFrameBytes});
    put(std::uint16_t{32});
    file << "data";
    put(kBytes);
    for (std::uint32_t i = 0; i < kFrames; ++i) {
        for (const float level : {0.1F, 0.2F, 0.3F, 0.4F}) {
            put(level);
        }
    }
    REQUIRE(file.good());
}

} // namespace

// Not a criterion of the spec: it shows that a failure elsewhere is the
// backend's, not the fixture's.
TEST_CASE("PipeWire tests: the private daemon records what a sink gets", "[pipewire-backend]") {
    PrivatePipeWire pipewire;
    pipewire.add_sink(stereo());
    pipewire.add_sink(surround());
    CHECK(pipewire.node_id(stereo().name) != pipewire.node_id(surround().name));

    const auto record = [&] {
        Recorder recorder{pipewire, surround().name, surround().positions, 48'000};
        REQUIRE(recorder.record_for(Milliseconds{200}));
        return recorder.stop();
    };
    // Nothing plays, so nothing is recorded.
    CHECK(record() == std::vector<float>(4, 0.0F));

    // PipeWire's own player, with a different level on each channel.
    const std::filesystem::path wav = pipewire.dir() / "levels.wav";
    write_levels(wav);
    {
        const Process player = PrivatePipeWire::launch(
            "pw-play", {"--target", surround().name, "--channel-map", "FL,FR,RL,RR", wav.string()},
            pipewire.dir() / "pw-play.log");
        REQUIRE(player.pid() > 0);
        REQUIRE(eventually([&] { return pipewire.node_id("pw-play").has_value(); }, kHang));
        REQUIRE(
            eventually([&] { return pipewire.graph_rate(surround().name).has_value(); }, kHang));
        const std::vector<float> peaks = record();
        CAPTURE(peaks);
        CHECK(has_levels(peaks));

        const std::string id = pipewire.node_id("pw-play").value_or("");
        REQUIRE(pipewire.run("wpctl", {"set-volume", id, "0.25"}).status == 0);
        CHECK_FALSE(has_levels(record()));
    }

    pipewire.remove_sink(surround().name);
    CHECK_FALSE(pipewire.node_id(surround().name).has_value());
    CHECK(pipewire.node_id(stereo().name).has_value());

    pipewire.kill();
    pipewire.start();
    CHECK_FALSE(pipewire.node_id(stereo().name).has_value());
}

TEST_CASE("PipeWire: listing the sinks", "[pipewire-backend]") {
    PrivatePipeWire pipewire;

    SECTION("their names, descriptions, channels, rates, and the default") {
        pipewire.add_sink(stereo());
        pipewire.add_sink(surround());
        pipewire.set_default(surround().name);

        const Listed listed = list_pipewire_devices();
        CAPTURE(error_text(listed));
        REQUIRE(listed.has_value());
        REQUIRE(listed->size() == 2);

        const PipeWireDevice& first = listed->at(0);
        CHECK(first.node_name == stereo().name);
        CHECK(first.description == stereo().description);
        CHECK(first.positions == Names{"FL", "FR"});
        CHECK(first.rates.default_rate == 48'000);
        CHECK(first.rates.listed == std::vector<std::uint32_t>{48'000});
        CHECK_FALSE(first.is_default);

        const PipeWireDevice& second = listed->at(1);
        CHECK(second.node_name == surround().name);
        CHECK(second.description == surround().description);
        CHECK(second.positions == Names{"FL", "FR", "RL", "RR"});
        CHECK(second.rates.default_rate == 48'000);
        CHECK(second.rates.listed.empty());
        CHECK(second.rates.lowest <= 44'100);
        CHECK(second.rates.highest >= 192'000);
        CHECK(second.is_default);
    }

    SECTION("in the same order when they're created the other way round") {
        pipewire.add_sink(surround());
        pipewire.add_sink(stereo());
        const Listed listed = list_pipewire_devices();
        CAPTURE(error_text(listed));
        REQUIRE(listed.has_value());
        REQUIRE(listed->size() == 2);
        CHECK(listed->at(0).node_name == stereo().name);
        CHECK(listed->at(1).node_name == surround().name);
    }

    SECTION("none") {
        const Listed listed = list_pipewire_devices();
        CAPTURE(error_text(listed));
        REQUIRE(listed.has_value());
        CHECK(listed->empty());
    }
}

TEST_CASE("PipeWire source: resolving the device", "[pipewire-backend]") {
    PrivatePipeWire pipewire;

    SECTION("a sink's name") {
        pipewire.add_sink(stereo());
        pipewire.add_sink(surround());
        pipewire.set_default(stereo().name);
        const Created created = PipeWireDeviceSource::create({.node_name = surround().name});
        CAPTURE(error_text(created));
        REQUIRE(created.has_value());
        CHECK((*created)->device().node_name == surround().name);
        CHECK((*created)->device().description == surround().description);
        CHECK((*created)->available());
    }

    SECTION("a name no sink has, until one does") {
        pipewire.add_sink(stereo());
        const Created created = PipeWireDeviceSource::create({.node_name = surround().name});
        CAPTURE(error_text(created));
        REQUIRE(created.has_value());
        PipeWireDeviceSource& source = **created;
        PipeWireDevice only_named;
        only_named.node_name = surround().name;
        CHECK(source.device() == only_named);
        CHECK_FALSE(source.available());

        LevelsGraph graph;
        RenderCore core{graph};
        const auto opened = source.open(core, kDefaultDriver);
        REQUIRE_FALSE(opened.has_value());
        CHECK(opened.error().kind == BackendError::Kind::OpenFailed);

        pipewire.add_sink(surround());
        CHECK(eventually([&] { return source.available(); }, kHang));
    }

    SECTION("no name: the default sink, which it then stays with") {
        pipewire.add_sink(stereo());
        pipewire.add_sink(surround());
        pipewire.set_default(surround().name);
        const Created created = PipeWireDeviceSource::create(PipeWireSourceConfig{});
        CAPTURE(error_text(created));
        REQUIRE(created.has_value());
        CHECK((*created)->device().node_name == surround().name);
        pipewire.set_default(stereo().name);
        CHECK((*created)->available());
        CHECK((*created)->device().node_name == surround().name);
    }

    SECTION("no name, and no sinks") {
        const Created created = PipeWireDeviceSource::create(PipeWireSourceConfig{});
        REQUIRE_FALSE(created.has_value());
        CHECK(created.error().kind == BackendError::Kind::OpenFailed);
    }
}
