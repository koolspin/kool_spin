// SPDX-License-Identifier: GPL-3.0-or-later
// Acceptance tests for specs/pipewire-default/spec.md: the real-time check
// without a device, and what its log line says (requirements 10 and 11).

#include <ks/engine_app/health.h>

#include <ks/core/realtime.h>
#include <ks/engine/audio_events.h>
#include <ks/engine/block.h>
#include <ks/engine/output_controller.h>
#include <ks/engine/paced_backend.h>
#include <ks/engine/render_core.h>
#include <ks/ipc/state.h>

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <cstdint>
#include <format>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {

using ks::engine::EventLine;
using ks::engine::Loss;
using ks::engine::OutputConfig;
using ks::engine::OutputController;
using ks::engine::OutputState;
using ks::engine::PacedConfig;
using ks::engine::PacedDeviceSource;
using ks::engine::RenderCore;
using ks::engine::SimulatedDevice;
using ks::engine_app::HealthMonitor;
using ks::engine_app::HealthReadings;

using Clock = std::chrono::steady_clock;

/// Long enough that missing it means a hang, not a slow machine.
constexpr std::chrono::seconds kHang{30};

class NullGraph final : public ks::engine::Graph {
public:
    void process(const ks::engine::Block& /*block*/) noexcept KS_NONBLOCKING override {}
};

/// Polls every 5 ms until `done`; false if it isn't within kHang.
template <typename Done>
bool poll_until(OutputController& controller, Done done) {
    const Clock::time_point deadline = Clock::now() + kHang;
    while (Clock::now() < deadline) {
        controller.poll();
        if (done()) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds{5});
    }
    return false;
}

/// The lines of a pass in which only the real-time check fails.
std::vector<EventLine> refused(std::uint64_t rtprio_limit) {
    HealthMonitor monitor;
    HealthReadings readings;
    readings.policy = ks::ipc::kPolicyOther;
    readings.rtprio_limit = rtprio_limit;
    return monitor.pass(Clock::now(), readings);
}

} // namespace

TEST_CASE("Health: real-time priority while freewheeling", "[pipewire-default]") {
    NullGraph graph;
    RenderCore core{graph};
    SimulatedDevice device;
    device.unplug(Loss::Reported);
    PacedDeviceSource source{device, PacedConfig{}};
    OutputController controller{core, source, OutputConfig{}};
    controller.start();
    REQUIRE(controller.state() == OutputState::Freewheeling);

    // A second of music, long after the freewheel driver's thread is known.
    bool known = false;
    REQUIRE(poll_until(controller, [&] {
        known = known || controller.driver_scheduling().has_value();
        return core.frames_rendered() >= 48'000;
    }));
    CHECK_FALSE(known);

    // Nor does it count while a device attaches. Once that plays, it does.
    device.plug_in();
    REQUIRE(poll_until(controller, [&] {
        const bool playing = controller.state() == OutputState::Playing;
        known = known || (!playing && controller.driver_scheduling().has_value());
        return playing;
    }));
    CHECK_FALSE(known);
    CHECK(poll_until(controller, [&] { return controller.driver_scheduling().has_value(); }));

    // With no reading, the check is unknown, and says nothing.
    HealthMonitor monitor;
    CHECK(monitor.pass(Clock::now(), HealthReadings{}).empty());
    CHECK((monitor.state().known & ks::ipc::kHealthRealtime) == 0);
    CHECK((monitor.state().failing & ks::ipc::kHealthRealtime) == 0);
}

TEST_CASE("Health: how to get real-time priority", "[pipewire-default]") {
#ifdef __linux__
    const std::string fix = ". To fix it, run \"sudo usermod -aG pipewire $USER\", then log out "
                            "and in again";
#else
    const std::string fix;
#endif
    const auto line = [](std::string_view limit) {
        return std::format("health: the audio thread isn't real-time (other); RLIMIT_RTPRIO is {}, "
                           "and 70 is needed",
                           limit);
    };

    for (const std::uint64_t limit : {std::uint64_t{0}, std::uint64_t{69}}) {
        const std::vector<EventLine> lines = refused(limit);
        REQUIRE(lines.size() == 1);
        CHECK(lines.front().level == ks::ipc::LogLevel::Warning);
        CHECK(lines.front().text == line(std::to_string(limit)) + fix);
    }
    // Where the limit allows it, the limit isn't what's wrong.
    const std::vector<EventLine> allowed = refused(70);
    REQUIRE(allowed.size() == 1);
    CHECK(allowed.front().text == line("70"));
    const std::vector<EventLine> unlimited = refused(ks::ipc::kUnlimited);
    REQUIRE(unlimited.size() == 1);
    CHECK(unlimited.front().text == line("unlimited"));
}
