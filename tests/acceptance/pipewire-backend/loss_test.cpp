// SPDX-License-Identifier: GPL-3.0-or-later
// Acceptance tests for specs/pipewire-backend/spec.md: the output controller
// through a sink that goes, a daemon that restarts, and one that hangs
// (requirements 5, 6, and 13).

#include <ks/engine/audio_backend.h>
#include <ks/engine/output_controller.h>
#include <ks/engine/pipewire_backend.h>
#include <ks/engine/render_core.h>

#include "pipewire_support.h"
#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <memory>
#include <vector>

namespace {

using ks::engine::BackendError;
using ks::engine::list_pipewire_devices;
using ks::engine::OutputConfig;
using ks::engine::OutputController;
using ks::engine::OutputState;
using ks::engine::PipeWireDeviceSource;
using ks::engine::RenderCore;
using ks::pipewire::test::Clock;
using ks::pipewire::test::error_text;
using ks::pipewire::test::eventually;
using ks::pipewire::test::has_levels;
using ks::pipewire::test::kHang;
using ks::pipewire::test::LevelsGraph;
using ks::pipewire::test::Milliseconds;
using ks::pipewire::test::PrivatePipeWire;
using ks::pipewire::test::Recorder;
using ks::pipewire::test::SinkSpec;

const SinkSpec& sink() {
    static const SinkSpec kSink{
        .name = "ks-sink", .description = "Sink", .positions = "FL FR RL RR"};
    return kSink;
}

const SinkSpec& other() {
    static const SinkSpec kSink{
        .name = "ks-other", .description = "Another sink", .positions = "FL FR"};
    return kSink;
}

/// Everything from the graph to the output controller, playing through sink().
class Player {
public:
    Player() : core_{graph_}, source_{make_source()}, controller_{core_, *source_, OutputConfig{}} {
        controller_.start();
        REQUIRE(reaches(OutputState::Playing));
    }

    /// Polls until the controller is in `state`, and has rendered since.
    [[nodiscard]] bool reaches(OutputState state) {
        return polled([&] { return controller_.state() == state; }) && renders();
    }

    /// Polls until 100 ms more has been rendered.
    [[nodiscard]] bool renders() {
        const std::uint64_t enough = core_.frames_rendered() + 4'410;
        return polled([&] { return core_.frames_rendered() >= enough; });
    }

    template <typename Done>
    [[nodiscard]] bool polled(Done done) {
        return eventually(
            [&] {
                controller_.poll();
                return done();
            },
            kHang);
    }

    [[nodiscard]] OutputController& controller() noexcept { return controller_; }
    [[nodiscard]] PipeWireDeviceSource& source() noexcept { return *source_; }

private:
    static std::unique_ptr<PipeWireDeviceSource> make_source() {
        auto created = PipeWireDeviceSource::create({.node_name = sink().name});
        CAPTURE(error_text(created));
        REQUIRE(created.has_value());
        return std::move(*created);
    }

    LevelsGraph graph_;
    RenderCore core_;
    std::unique_ptr<PipeWireDeviceSource> source_;
    OutputController controller_;
};

} // namespace

TEST_CASE("PipeWire: a sink that goes and returns", "[pipewire-backend]") {
    PrivatePipeWire pipewire;
    pipewire.add_sink(sink());
    pipewire.add_sink(other());
    // Where PipeWire would move a stream that let it.
    pipewire.set_default(other().name);
    Player player;
    Recorder elsewhere{pipewire, other().name, other().positions};

    pipewire.remove_sink(sink().name);
    REQUIRE(player.reaches(OutputState::Freewheeling));
    REQUIRE(elsewhere.record_for(Milliseconds{300}));

    pipewire.add_sink(sink());
    REQUIRE(player.reaches(OutputState::Playing));
    CHECK(player.controller().device_sample_rate() == 44'100);
    CHECK(player.controller().device_channels() == 4);

    // It's heard again, where it was, and never was elsewhere.
    Recorder recorder{pipewire, sink().name, sink().positions};
    REQUIRE(recorder.record_for(Milliseconds{200}));
    const std::vector<float> peaks = recorder.stop();
    CAPTURE(peaks);
    CHECK(has_levels(peaks));
    CHECK(elsewhere.stop() == std::vector<float>(2, 0.0F));
}

TEST_CASE("PipeWire: the daemon restarts", "[pipewire-backend]") {
    PrivatePipeWire pipewire;
    pipewire.add_sink(sink());
    Player player;

    pipewire.kill();
    REQUIRE(player.reaches(OutputState::Freewheeling));
    CHECK_FALSE(player.source().available());

    pipewire.start();
    pipewire.add_sink(sink());
    REQUIRE(player.reaches(OutputState::Playing));
}

TEST_CASE("PipeWire: a daemon that doesn't answer", "[pipewire-backend]") {
    PrivatePipeWire pipewire;
    pipewire.add_sink(sink());
    Player player;

    pipewire.freeze();
    REQUIRE(player.polled([&] { return player.controller().state() != OutputState::Playing; }));
    // The music's clock runs on, while the controller tries the sink again.
    CHECK(player.renders());

    // It never waits: 100 calls take far less than the 2 s listing allows.
    const Clock::time_point before = Clock::now();
    for (int i = 0; i < 100; ++i) {
        static_cast<void>(player.source().available());
    }
    CHECK(Clock::now() - before < Milliseconds{1'500});

    const auto listed = list_pipewire_devices();
    REQUIRE_FALSE(listed.has_value());
    CHECK(listed.error().kind == BackendError::Kind::OpenFailed);

    pipewire.thaw();
    CHECK(player.reaches(OutputState::Playing));
}
