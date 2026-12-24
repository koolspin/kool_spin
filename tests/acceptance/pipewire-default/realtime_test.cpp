// SPDX-License-Identifier: GPL-3.0-or-later
// Acceptance tests for specs/pipewire-default/spec.md: PipeWire's real-time
// module, and reading a thread's priority from the kernel (requirements 7 to
// 9). Each needs a hard RLIMIT_RTPRIO of 95, and raises the soft one itself.

#include <ks/core/realtime.h>

#include <ks/engine/block.h>
#include <ks/engine/miniaudio_backend.h>
#include <ks/engine/output_controller.h>
#include <ks/engine/paced_backend.h>
#include <ks/engine/render_core.h>
#include <ks/engine/system_backend.h>
#include <ks/engine/thread_priority.h>

#include "pipewire_support.h"
#include <catch2/catch_test_macros.hpp>
#include <sched.h>
#include <sys/resource.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <latch>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {

using ks::engine::create_system_source;
using ks::engine::kRealtimePriority;
using ks::engine::MiniaudioBackends;
using ks::engine::OutputConfig;
using ks::engine::OutputController;
using ks::engine::OutputState;
using ks::engine::PacedConfig;
using ks::engine::PacedDeviceSource;
using ks::engine::read_scheduling;
using ks::engine::RenderCore;
using ks::engine::SchedulingPolicy;
using ks::engine::SimulatedDevice;
using ks::engine::ThreadScheduling;
using ks::pipewire::test::error_text;
using ks::pipewire::test::eventually;
using ks::pipewire::test::kHang;
using ks::pipewire::test::LevelsGraph;
using ks::pipewire::test::PrivatePipeWire;

constexpr rlim_t kLimit = 95;
constexpr ThreadScheduling kNotRealtime{.policy = SchedulingPolicy::Other, .priority = 0};

/// Skips the test where this process can't have real-time priority, or fails
/// it if KS_REQUIRE_REALTIME is 1.
void needs_realtime() {
    rlimit limit{};
    REQUIRE(::getrlimit(RLIMIT_RTPRIO, &limit) == 0);
    if (limit.rlim_max >= kLimit) {
        return;
    }
    // NOLINTNEXTLINE(concurrency-mt-unsafe): the test has no other thread yet
    const char* const required = std::getenv("KS_REQUIRE_REALTIME");
    if (required != nullptr && std::string_view{required} == "1") {
        FAIL("KS_REQUIRE_REALTIME=1, but the hard RLIMIT_RTPRIO is " << limit.rlim_max);
    }
    SKIP("the hard RLIMIT_RTPRIO is below 95");
}

/// The soft RLIMIT_RTPRIO, while this exists.
class SoftLimit {
public:
    explicit SoftLimit(rlim_t limit) {
        REQUIRE(::getrlimit(RLIMIT_RTPRIO, &before_) == 0);
        const rlimit wanted{.rlim_cur = limit, .rlim_max = before_.rlim_max};
        REQUIRE(::setrlimit(RLIMIT_RTPRIO, &wanted) == 0);
    }
    SoftLimit(const SoftLimit&) = delete;
    SoftLimit& operator=(const SoftLimit&) = delete;
    SoftLimit(SoftLimit&&) = delete;
    SoftLimit& operator=(SoftLimit&&) = delete;
    ~SoftLimit() { static_cast<void>(::setrlimit(RLIMIT_RTPRIO, &before_)); }

private:
    rlimit before_{};
};

/// Sets a thread's scheduling by system call, as rtkit does from its own
/// process: glibc doesn't see it.
bool set_scheduling(pid_t thread, int policy, int priority) {
    const sched_param param{.sched_priority = priority};
    return ::sched_setscheduler(thread, policy, &param) == 0;
}

/// The kernel's IDs of this process's threads.
std::vector<pid_t> threads() {
    std::vector<pid_t> ids;
    for (const auto& task : std::filesystem::directory_iterator{"/proc/self/task"}) {
        ids.push_back(static_cast<pid_t>(std::stoi(task.path().filename().string())));
    }
    return ids;
}

} // namespace

TEST_CASE("Real time: PipeWire's module raises the thread", "[pipewire-default]") {
    needs_realtime();
    PrivatePipeWire pipewire;
    pipewire.add_sink({.name = "ks-a", .description = "Sink A", .positions = "FL FR"});
    const SoftLimit limit{kLimit};

    const auto created = create_system_source({.fallback = MiniaudioBackends::Null});
    CAPTURE(error_text(created));
    REQUIRE(created.has_value());
    LevelsGraph graph;
    RenderCore core{graph};
    OutputController controller{core, *created->source, OutputConfig{}};
    controller.start();
    std::optional<ThreadScheduling> scheduling;
    REQUIRE(eventually(
        [&] {
            controller.poll();
            scheduling = controller.driver_scheduling();
            return scheduling.has_value();
        },
        kHang));
    REQUIRE(controller.state() == OutputState::Playing);

    // The module's own priority, 83 unless its settings say otherwise.
    const ThreadScheduling found = scheduling.value_or(ThreadScheduling{});
    CHECK(found.policy == SchedulingPolicy::Fifo);
    CHECK(found.priority > kRealtimePriority);
}

TEST_CASE("Real time: reading the kernel's answer", "[pipewire-default]") {
    needs_realtime();
    const SoftLimit limit{kLimit};
    std::atomic<pid_t> id{0};
    std::latch started{1};
    std::latch finish{1};
    std::thread thread{[&] {
        id = ::gettid();
        started.count_down();
        finish.wait();
    }};
    started.wait();

    const ThreadScheduling before = read_scheduling(thread.native_handle());
    const bool raised = set_scheduling(id, SCHED_RR, 20);
    const ThreadScheduling real_time = read_scheduling(thread.native_handle());
    const bool lowered = set_scheduling(id, SCHED_OTHER, 0);
    const ThreadScheduling after = read_scheduling(thread.native_handle());
    // As rtkit sets it.
    const bool again = set_scheduling(id, SCHED_RR | SCHED_RESET_ON_FORK, 20);
    const ThreadScheduling from_rtkit = read_scheduling(thread.native_handle());
    finish.count_down();
    thread.join();

    const ThreadScheduling round_robin{.policy = SchedulingPolicy::RoundRobin, .priority = 20};
    REQUIRE((raised && lowered && again));
    CHECK(before == kNotRealtime);
    CHECK(real_time == round_robin);
    CHECK(after == kNotRealtime);
    CHECK(from_rtkit == round_robin);
}

TEST_CASE("Real time: a priority that comes late or goes", "[pipewire-default]") {
    needs_realtime();
    if (::geteuid() == 0) {
        SKIP("root ignores RLIMIT_RTPRIO");
    }
    LevelsGraph graph;
    RenderCore core{graph};
    SimulatedDevice device;
    PacedDeviceSource source{device, PacedConfig{}};
    OutputController controller{core, source, OutputConfig{}};
    // ThreadSanitizer starts a thread of its own with a program's first one.
    std::thread{[] {}}.join();
    const std::vector<pid_t> before = threads();
    controller.start();
    REQUIRE(controller.state() == OutputState::Playing);

    // The device's thread asks for nothing, and what the controller asks for
    // is refused.
    {
        const SoftLimit refuse{0};
        REQUIRE(eventually(
            [&] {
                controller.poll();
                return controller.driver_scheduling().has_value();
            },
            kHang));
        CHECK(controller.driver_scheduling() == kNotRealtime);
    }
    std::vector<pid_t> started = threads();
    std::erase_if(started, [&](pid_t id) { return std::ranges::contains(before, id); });
    REQUIRE(started.size() == 1);

    // It comes late.
    const SoftLimit allow{kLimit};
    REQUIRE(set_scheduling(started.front(), SCHED_RR, 20));
    controller.poll();
    CHECK(controller.driver_scheduling() ==
          ThreadScheduling{.policy = SchedulingPolicy::RoundRobin, .priority = 20});

    // It goes, and the controller doesn't ask again, though it would get it.
    REQUIRE(set_scheduling(started.front(), SCHED_OTHER, 0));
    const std::uint64_t enough = core.frames_rendered() + 24'000;
    REQUIRE(eventually(
        [&] {
            controller.poll();
            return core.frames_rendered() >= enough;
        },
        kHang));
    CHECK(controller.driver_scheduling() == kNotRealtime);
}
