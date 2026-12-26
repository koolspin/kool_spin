// SPDX-License-Identifier: GPL-3.0-or-later
#include <ks/engine/render_core.h>

#include <ks/core/realtime.h>
#include <ks/engine/block.h>
#include <ks/engine/interleave.h>
#include <ks/engine/offline.h>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <thread>
#include <vector>

namespace {

using ks::engine::Block;
using ks::engine::DriverId;
using ks::engine::frames_to_duration;
using ks::engine::Graph;
using ks::engine::kMaxBlockFrames;
using ks::engine::OfflineConfig;
using ks::engine::render_interleaved;
using ks::engine::render_offline;
using ks::engine::RenderCore;
using ks::engine::RenderResult;

/// Writes 1 to every sample, and records the size of each block, up to 16.
class CountingGraph final : public Graph {
public:
    void process(const Block& block) noexcept KS_NONBLOCKING override {
        for (const std::span<float> channel : block.channels) {
            for (float& sample : channel.first(block.frames)) {
                sample = 1.0F;
            }
        }
        if (count_ < sizes_.size()) {
            std::span{sizes_}[count_] = block.frames;
        }
        ++count_;
    }

    [[nodiscard]] std::vector<std::size_t> sizes() const {
        const std::span<const std::size_t> recorded = std::span{sizes_}.first(count_);
        return {recorded.begin(), recorded.end()};
    }

    [[nodiscard]] std::size_t count() const noexcept { return count_; }

private:
    std::array<std::size_t, 16> sizes_{};
    std::size_t count_ = 0;
};

/// Records the output latency of each block, up to 16.
class LatencyGraph final : public Graph {
public:
    void process(const Block& block) noexcept KS_NONBLOCKING override {
        if (count_ < latencies_.size()) {
            std::span{latencies_}[count_] = block.output_latency;
        }
        ++count_;
    }

    [[nodiscard]] std::vector<std::chrono::nanoseconds> latencies() const {
        const std::span<const std::chrono::nanoseconds> recorded =
            std::span{latencies_}.first(count_);
        return {recorded.begin(), recorded.end()};
    }

private:
    std::array<std::chrono::nanoseconds, 16> latencies_{};
    std::size_t count_ = 0;
};

/// Counts calls to rendered(), and keeps the last stats it got.
class HookGraph final : public Graph {
public:
    void process(const Block& /*block*/) noexcept KS_NONBLOCKING override {}

    void rendered(const Block& /*block*/,
                  const ks::engine::RenderStats& stats) noexcept KS_NONBLOCKING override {
        ++hooks_;
        last_ = stats;
    }

    [[nodiscard]] std::size_t hooks() const noexcept { return hooks_; }
    [[nodiscard]] const ks::engine::RenderStats& last() const noexcept { return last_; }

private:
    std::size_t hooks_ = 0;
    ks::engine::RenderStats last_;
};

/// While rendering, renders a whole device callback through the same core,
/// as a second driver would if its callback arrived mid-render.
class NestedDeviceGraph final : public Graph {
public:
    NestedDeviceGraph(std::span<const std::span<float>> scratch, std::span<float> interleaved)
        : scratch_{scratch}, interleaved_{interleaved} {}

    void set_core(RenderCore& core) noexcept { core_ = &core; }

    void process(const Block& /*block*/) noexcept KS_NONBLOCKING override {
        nested_frames_ = render_interleaved(*core_, scratch_, interleaved_, 2, 48'000, {});
    }

    [[nodiscard]] std::size_t nested_frames() const noexcept { return nested_frames_; }

private:
    RenderCore* core_ = nullptr;
    std::span<const std::span<float>> scratch_;
    std::span<float> interleaved_;
    std::size_t nested_frames_ = 1;
};

} // namespace

TEST_CASE("frames_to_duration saturates instead of overflowing", "[engine]") {
    using std::chrono::nanoseconds;
    // Just below the limit: still exact.
    REQUIRE(frames_to_duration(9'223'372'035, 1) == nanoseconds{9'223'372'035'000'000'000});
    REQUIRE(frames_to_duration(std::numeric_limits<std::uint64_t>::max(), 1) == nanoseconds::max());
    REQUIRE(frames_to_duration(std::numeric_limits<std::uint64_t>::max(), 48'000) ==
            nanoseconds::max());
}

TEST_CASE("Offline rendering keeps the configured block boundaries", "[engine]") {
    CountingGraph graph;
    RenderCore core{graph};
    std::vector<float> samples(1400);
    const std::array<std::span<float>, 1> output{std::span{samples}};
    const OfflineConfig config{.sample_rate = 48'000, .block_frames = 700, .start_time = {}};

    REQUIRE(render_offline(core, config, output) == 1400);
    REQUIRE(graph.sizes() == std::vector<std::size_t>{kMaxBlockFrames, 188, kMaxBlockFrames, 188});
}

TEST_CASE("Offline rendering of no frames renders nothing", "[engine]") {
    CountingGraph graph;
    RenderCore core{graph};
    const std::array<std::span<float>, 2> output{};
    const OfflineConfig config{.sample_rate = 48'000, .block_frames = 64, .start_time = {}};

    REQUIRE(render_offline(core, config, output) == 0);
    REQUIRE(graph.count() == 0);
}

TEST_CASE("A device callback that arrives mid-render plays silence", "[engine]") {
    std::vector<float> scratch_storage(2 * kMaxBlockFrames, 5.0F);
    const std::array<std::span<float>, 2> scratch{std::span{scratch_storage}.first(kMaxBlockFrames),
                                                  std::span{scratch_storage}.last(kMaxBlockFrames)};
    std::vector<float> device(std::size_t{2} * 1000, 5.0F);

    NestedDeviceGraph graph{scratch, device};
    RenderCore core{graph};
    graph.set_core(core);

    std::vector<float> samples(64);
    const std::array<std::span<float>, 1> channels{std::span{samples}};
    REQUIRE(core.try_render(Block{
                .channels = channels, .frames = 64, .sample_rate = 48'000, .host_time = {}}) ==
            ks::engine::RenderResult::Rendered);

    REQUIRE(graph.nested_frames() == 0);
    for (const float sample : device) {
        REQUIRE(sample == 0.0F);
    }
    REQUIRE(core.frames_rendered() == 64);
}

TEST_CASE("A device callback of no frames renders nothing", "[engine]") {
    CountingGraph graph;
    RenderCore core{graph};
    std::vector<float> scratch_storage(kMaxBlockFrames);
    const std::array<std::span<float>, 1> scratch{std::span{scratch_storage}};

    REQUIRE(render_interleaved(core, scratch, {}, 1, 48'000, {}) == 0);
    REQUIRE(graph.count() == 0);
}

TEST_CASE("A device callback's output latency reaches every block it splits into", "[engine]") {
    LatencyGraph graph;
    RenderCore core{graph};
    std::vector<float> scratch_storage(kMaxBlockFrames);
    const std::array<std::span<float>, 1> scratch{std::span{scratch_storage}};
    // Three full blocks and a partial one.
    std::vector<float> device((3 * kMaxBlockFrames) + 10);
    const std::chrono::nanoseconds latency{7'250'000};

    REQUIRE(render_interleaved(core, scratch, device, 1, 48'000, {}, {}, latency) == device.size());
    REQUIRE(graph.latencies() == std::vector<std::chrono::nanoseconds>(4, latency));

    LatencyGraph defaulted;
    RenderCore default_core{defaulted};
    REQUIRE(render_interleaved(default_core, scratch, device, 1, 48'000, {}) == device.size());
    REQUIRE(defaulted.latencies() == std::vector<std::chrono::nanoseconds>(4));
}

TEST_CASE("The rendered hook skips skipped and rejected blocks", "[engine]") {
    HookGraph graph;
    RenderCore core{graph};
    std::vector<float> samples(64);
    const std::array<std::span<float>, 1> channels{std::span{samples}};
    const Block block{.channels = channels, .frames = 64, .sample_rate = 48'000, .host_time = {}};

    // Rejected: no frames.
    Block empty = block;
    empty.frames = 0;
    REQUIRE(core.try_render(empty) == ks::engine::RenderResult::Rejected);
    // Skipped: another driver is active.
    REQUIRE(core.try_render(block, ks::engine::DriverId{1}) == ks::engine::RenderResult::Skipped);
    REQUIRE(graph.hooks() == 0);
    REQUIRE(core.blocks_rendered() == 0);

    REQUIRE(core.try_render(block) == ks::engine::RenderResult::Rendered);
    REQUIRE(core.try_render(block, ks::engine::DriverId{1}) == ks::engine::RenderResult::Skipped);
    REQUIRE(core.try_render(block) == ks::engine::RenderResult::Rendered);
    REQUIRE(graph.hooks() == 2);
    REQUIRE(core.blocks_rendered() == 2);
    REQUIRE(graph.last().blocks_rendered == 2);
    REQUIRE(graph.last().frames_rendered == 128);
    REQUIRE(graph.last().render_time == core.render_time());
    REQUIRE(graph.last().render_load == core.render_load());
    REQUIRE(graph.last().peak_render_load == core.peak_render_load());
}

TEST_CASE("Render timing reads 0 before the first block", "[engine]") {
    HookGraph graph;
    const RenderCore core{graph};
    REQUIRE(core.blocks_rendered() == 0);
    REQUIRE(core.late_blocks() == 0);
    REQUIRE(core.render_time() == std::chrono::nanoseconds{0});
    REQUIRE(core.render_load() == 0.0);
    REQUIRE(core.peak_render_load() == 0.0);
}

TEST_CASE("The core keeps its mute and output state", "[engine]") {
    HookGraph graph;
    RenderCore core{graph};
    REQUIRE_FALSE(core.muted());
    core.set_muted(true);
    REQUIRE(core.muted());
    core.set_muted(false);
    REQUIRE_FALSE(core.muted());

    REQUIRE(core.output_state() == ks::engine::OutputState::Stopped);
    core.set_output_state(ks::engine::OutputState::Freewheeling);
    REQUIRE(core.output_state() == ks::engine::OutputState::Freewheeling);
    core.set_output_state(ks::engine::OutputState::Stopped);
    REQUIRE(core.output_state() == ks::engine::OutputState::Stopped);
}

TEST_CASE("Interleaving no channels succeeds and writes nothing", "[engine]") {
    std::vector<float> interleaved(4, 5.0F);
    REQUIRE(ks::engine::interleave({}, 10, interleaved));
    REQUIRE(interleaved == std::vector<float>(4, 5.0F));
}

TEST_CASE("Render core: an inactive driver never makes the active one skip", "[engine]") {
    // After a handover, the old driver's thread calls back until the control
    // thread has stopped it.
    constexpr DriverId kOld{1};
    constexpr DriverId kNew{2};
    constexpr std::size_t kFrames = 16;
    constexpr int kBlocks = 100'000;
    CountingGraph graph;
    RenderCore core{graph};
    core.activate(kNew);

    std::atomic<bool> stop{false};
    std::atomic<std::uint64_t> old_blocks{0};
    std::atomic<std::uint64_t> old_rendered{0};
    std::thread old_driver{[&] {
        std::array<float, kFrames> samples{};
        const std::array<std::span<float>, 1> channels{samples};
        const Block block{
            .channels = channels, .frames = kFrames, .sample_rate = 48'000, .host_time = {}};
        while (!stop.load()) {
            old_rendered += core.try_render(block, kOld) == RenderResult::Rendered ? 1U : 0U;
            ++old_blocks;
        }
    }};
    while (old_blocks.load() == 0) {
        std::this_thread::yield();
    }

    std::array<float, kFrames> samples{};
    const std::array<std::span<float>, 1> channels{samples};
    const Block block{
        .channels = channels, .frames = kFrames, .sample_rate = 48'000, .host_time = {}};
    int skipped = 0;
    for (int i = 0; i < kBlocks; ++i) {
        skipped += core.try_render(block, kNew) == RenderResult::Rendered ? 0 : 1;
    }
    stop = true;
    old_driver.join();

    CHECK(skipped == 0);
    CHECK(old_rendered.load() == 0);
    CHECK(graph.count() == std::size_t{kBlocks});
}
