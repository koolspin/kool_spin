// SPDX-License-Identifier: GPL-3.0-or-later
// Acceptance tests for specs/device-loss/spec.md: the output controller.

#include <ks/engine/output_controller.h>

#include <ks/engine/block.h>
#include <ks/engine/paced_backend.h>
#include <ks/engine/render_core.h>

#include "hardware.h"
#include "test_support.h"
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <span>
#include <thread>

namespace {

using ks::engine::frames_to_duration;
using ks::engine::Loss;
using ks::engine::OutputConfig;
using ks::engine::OutputController;
using ks::engine::OutputState;
using ks::engine::PacedConfig;
using ks::engine::PacedDeviceSource;
using ks::engine::RenderCore;
using ks::engine::SimulatedDevice;
using ks::engine::test::BlockRecord;
using ks::engine::test::Clock;
using ks::engine::test::kTimingTolerance;
using ks::engine::test::RecordingGraph;
using ks::engine::test::seconds_off;
using ks::engine::test::TimePoint;

using std::chrono::milliseconds;

constexpr std::uint32_t kRate = 48'000;
constexpr milliseconds kPollInterval{5};

/// Longer than any machine holds a thread up: missing it is a hang.
constexpr milliseconds kHang{30'000};

constexpr double kToleranceMs = static_cast<double>(kTimingTolerance.count());

/// Polls every 5 ms for `duration`.
void poll_for(OutputController& controller, milliseconds duration) {
    const TimePoint end = Clock::now() + duration;
    while (Clock::now() < end) {
        controller.poll();
        std::this_thread::sleep_for(kPollInterval);
    }
}

/// Polls every 5 ms until the controller is in `state`, or `timeout` passes.
/// Returns whether it got there.
bool poll_until(OutputController& controller, OutputState state, milliseconds timeout) {
    const TimePoint deadline = Clock::now() + timeout;
    while (controller.state() != state) {
        if (Clock::now() >= deadline) {
            return false;
        }
        controller.poll();
        std::this_thread::sleep_for(kPollInterval);
    }
    return true;
}

/// An output on a simulated device, rendering a recording graph.
struct Output {
    RecordingGraph graph{100'000};
    RenderCore core{graph};
    SimulatedDevice device;
    PacedDeviceSource source;
    OutputController controller{
        core, source,
        OutputConfig{.stall_timeout = milliseconds{100}, .retry_interval = milliseconds{200}}};
    /// How often poll() has found that the device or the freewheel driver has
    /// taken over.
    std::uint64_t takeovers = 0;

    explicit Output(std::uint32_t rate)
        : source{device, PacedConfig{.sample_rate = rate, .channels = 2, .period_frames = 256}} {}

    void poll() {
        const OutputState before = controller.state();
        controller.poll();
        const OutputState after = controller.state();
        if ((after == OutputState::Playing) != (before == OutputState::Playing)) {
            ++takeovers;
        }
    }

    /// Polls every 5 ms until `done()`. Returns false if that hangs.
    template <typename Done>
    bool poll_until(Done done) {
        const TimePoint deadline = Clock::now() + kHang;
        while (!done()) {
            if (Clock::now() >= deadline) {
                return false;
            }
            poll();
            std::this_thread::sleep_for(kPollInterval);
        }
        return true;
    }

    bool reaches(OutputState state) {
        return poll_until([this, state] { return controller.state() == state; });
    }

    /// Polls until 300 ms of frames have rendered in `state`, and it's still
    /// in it. A machine that holds the device up for longer than the stall
    /// timeout makes the controller freewheel until it has the device back:
    /// what renders meanwhile doesn't count.
    bool renders_in(OutputState state) {
        std::uint64_t in_state = 0;
        std::uint64_t last = core.frames_rendered();
        bool was_in_state = controller.state() == state;
        return poll_until([&] {
            const bool is_in_state = controller.state() == state;
            const std::uint64_t now = core.frames_rendered();
            if (was_in_state && is_in_state) {
                in_state += now - last;
            }
            last = now;
            was_in_state = is_in_state;
            return is_in_state && in_state >= kRate * 3 / 10;
        });
    }

    /// Polls until what has rendered reaches real time.
    bool catches_up() {
        return poll_until(
            [this] { return core.rendered_until() >= Clock::now() - kTimingTolerance; });
    }
};

/// True if `record` starts when `previous` ends. A host time is rounded to a
/// nanosecond.
bool follows_on(const BlockRecord& previous, const BlockRecord& record) {
    const TimePoint end = previous.host_time + frames_to_duration(previous.frames, kRate);
    return std::chrono::abs(record.host_time - end) <= std::chrono::nanoseconds{2};
}

double ms_since(TimePoint time) {
    return std::chrono::duration<double, std::milli>(Clock::now() - time).count();
}

/// The largest distance, in seconds, between a block's position (frames
/// rendered before it) and where real time puts it (its host time, from the
/// first block's).
double worst_position_error(std::span<const BlockRecord> records) {
    double worst = 0.0;
    for (const BlockRecord& record : records) {
        const auto elapsed = record.host_time - records.front().host_time;
        worst = std::max(worst, seconds_off(record.first_frame, kRate, elapsed));
    }
    return worst;
}

} // namespace

TEST_CASE("Output: a silent device loss keeps the clock running", "[output]") {
    Output output{kRate};
    OutputController& controller = output.controller;

    controller.start();
    REQUIRE(controller.state() == OutputState::Playing);
    REQUIRE(output.renders_in(OutputState::Playing));

    // The device goes, and the freewheel driver takes over, catches up, and
    // stays: there's nothing to go back to.
    output.device.unplug(Loss::Silent);
    const std::size_t at_loss = output.graph.records().size();
    REQUIRE(output.reaches(OutputState::Freewheeling));
    const std::uint64_t takeovers = output.takeovers;
    REQUIRE(output.renders_in(OutputState::Freewheeling));
    REQUIRE(output.catches_up());
    REQUIRE(controller.state() == OutputState::Freewheeling);
    REQUIRE(output.takeovers == takeovers);

    output.device.plug_in();
    REQUIRE(output.renders_in(OutputState::Playing));
    REQUIRE(output.catches_up());

    controller.stop();
    const TimePoint stopped = Clock::now();
    REQUIRE(controller.state() == OutputState::Stopped);

    const std::span<const BlockRecord> records = output.graph.records();
    REQUIRE(records.size() == output.graph.calls());
    REQUIRE_FALSE(records.empty());

    // Fade-in marks: the first block, the first freewheel block, and the
    // first block from the returned device. A busy machine can stall the
    // device, and each takeover that follows marks one more.
    std::uint64_t resumed = 0;
    for (const BlockRecord& record : records) {
        resumed += record.resumed ? 1 : 0;
    }
    REQUIRE(records.front().resumed);
    CAPTURE(output.takeovers);
    REQUIRE(output.takeovers >= 2);
    REQUIRE(resumed >= 3);
    REQUIRE(resumed <= output.takeovers + 1);

    // The clock kept running: each driver's blocks follow on from each other,
    // and the freewheel driver's first from the lost device's last.
    bool lost = false;
    for (std::size_t i = 1; i < records.size(); ++i) {
        CAPTURE(i, at_loss);
        const bool freewheels = !lost && i >= at_loss && records[i].resumed;
        if (!records[i].resumed || freewheels) {
            REQUIRE(follows_on(records[i - 1], records[i]));
        }
        lost = lost || freewheels;
    }
    REQUIRE(lost);
    // Never ahead of real time.
    REQUIRE(records.back().host_time <= stopped);

    // Nothing renders after stop().
    const std::uint64_t frames = output.core.frames_rendered();
    const std::size_t calls = output.graph.calls();
    std::this_thread::sleep_for(milliseconds{100});
    REQUIRE(output.graph.calls() == calls);
    REQUIRE(output.core.frames_rendered() == frames);
}

TEST_CASE("Output: timing a silent device loss", "[output][hardware]") {
    ks::test::hardware_test_only();
    Output output{kRate};
    OutputController& controller = output.controller;

    const TimePoint started = Clock::now();
    controller.start();
    REQUIRE(controller.state() == OutputState::Playing);
    poll_for(controller, milliseconds{300});
    CHECK(controller.state() == OutputState::Playing);

    const TimePoint unplugged = Clock::now();
    output.device.unplug(Loss::Silent);
    REQUIRE(output.reaches(OutputState::Freewheeling));
    const double noticed_ms = ms_since(unplugged);
    poll_for(controller, milliseconds{300});
    CHECK(controller.state() == OutputState::Freewheeling);

    const TimePoint plugged_in = Clock::now();
    output.device.plug_in();
    REQUIRE(output.reaches(OutputState::Playing));
    const double returned_ms = ms_since(plugged_in);
    poll_for(controller, milliseconds{300});
    CHECK(controller.state() == OutputState::Playing);

    controller.stop();
    const TimePoint stopped = Clock::now();
    const double off_ms =
        seconds_off(output.core.frames_rendered(), kRate, stopped - started) * 1'000.0;
    const double worst_ms = worst_position_error(output.graph.records()) * 1'000.0;

    ks::test::report_measurement("device lost, freewheeling after", noticed_ms, "ms", 1'000);
    ks::test::report_measurement("device back, playing after", returned_ms, "ms", 2'000);
    ks::test::report_measurement("device lost and back, clock off real time", off_ms, "ms",
                                 kToleranceMs);
    ks::test::report_measurement("device lost and back, worst block off real time", worst_ms, "ms",
                                 kToleranceMs);
    CHECK(noticed_ms <= 1'000.0);
    CHECK(returned_ms <= 2'000.0);
    CHECK(off_ms <= kToleranceMs);
    CHECK(worst_ms <= kToleranceMs);
    CHECK(std::ranges::count_if(output.graph.records(), &BlockRecord::resumed) == 3);
}

TEST_CASE("Output: a reported loss is noticed at once", "[output]") {
    RecordingGraph graph{0};
    RenderCore core{graph};
    SimulatedDevice device;
    PacedDeviceSource source{
        device, PacedConfig{.sample_rate = kRate, .channels = 2, .period_frames = 256}};
    // A stall timeout this long can't be what notices the loss.
    OutputController controller{core, source,
                                OutputConfig{.stall_timeout = std::chrono::seconds{10},
                                             .retry_interval = milliseconds{200}}};

    controller.start();
    REQUIRE(controller.state() == OutputState::Playing);
    poll_for(controller, milliseconds{100});

    device.unplug(Loss::Reported);
    REQUIRE(poll_until(controller, OutputState::Freewheeling, milliseconds{1000}));
    controller.stop();
    REQUIRE(controller.state() == OutputState::Stopped);
}

TEST_CASE("Output: with no device at start, it freewheels until one appears", "[output]") {
    constexpr std::uint32_t kDeviceRate = 44'100;
    Output output{kDeviceRate};
    OutputController& controller = output.controller;
    output.device.unplug(Loss::Silent);

    const TimePoint before_start = Clock::now();
    controller.start();
    const TimePoint after_start = Clock::now();
    REQUIRE(controller.state() == OutputState::Freewheeling);
    REQUIRE(output.renders_in(OutputState::Freewheeling));
    REQUIRE(output.catches_up());
    REQUIRE(controller.state() == OutputState::Freewheeling);
    REQUIRE(output.takeovers == 0);

    // Freewheeling at the default format, from start() on, leaving nothing
    // out.
    const std::span<const BlockRecord> records = output.graph.records();
    REQUIRE_FALSE(records.empty());
    REQUIRE(records.front().host_time >= before_start);
    REQUIRE(records.front().host_time <= after_start);
    for (std::size_t i = 0; i < records.size(); ++i) {
        CAPTURE(i);
        REQUIRE(records[i].sample_rate == kRate);
        REQUIRE(records[i].channels == 2);
        REQUIRE((i == 0 || follows_on(records[i - 1], records[i])));
    }

    // The device's own format takes over.
    output.device.plug_in();
    REQUIRE(output.reaches(OutputState::Playing));
    REQUIRE(output.poll_until(
        [&output] { return output.graph.records().back().sample_rate == kDeviceRate; }));
    controller.stop();
    REQUIRE(output.graph.records().back().sample_rate == kDeviceRate);
}

TEST_CASE("Output: timing a start with no device", "[output][hardware]") {
    ks::test::hardware_test_only();
    Output output{kRate};
    output.device.unplug(Loss::Silent);

    const TimePoint started = Clock::now();
    output.controller.start();
    poll_for(output.controller, milliseconds{300});
    REQUIRE(output.controller.state() == OutputState::Freewheeling);
    const std::uint64_t frames = output.core.frames_rendered();
    const double off_ms = seconds_off(frames, kRate, Clock::now() - started) * 1'000.0;

    const TimePoint plugged_in = Clock::now();
    output.device.plug_in();
    REQUIRE(output.reaches(OutputState::Playing));
    const double playing_ms = ms_since(plugged_in);
    output.controller.stop();

    ks::test::report_measurement("no device, off real time after 300 ms", off_ms, "ms",
                                 kToleranceMs);
    ks::test::report_measurement("a first device, playing after", playing_ms, "ms", 2'000);
    CHECK(off_ms <= kToleranceMs);
    CHECK(playing_ms <= 2'000.0);
}
