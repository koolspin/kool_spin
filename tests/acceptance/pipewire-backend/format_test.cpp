// SPDX-License-Identifier: GPL-3.0-or-later
// Acceptance tests for specs/pipewire-backend/spec.md: the format a sink is
// opened in (requirement 7). They need no PipeWire, and run everywhere.

#include <format>

#include <ks/engine/audio_backend.h>
#include <ks/engine/block.h>
#include <ks/engine/pipewire_backend.h>

#include <catch2/catch_test_macros.hpp>

#include <cstddef>
#include <cstdint>
#include <expected>
#include <string>
#include <utility>
#include <vector>

namespace {

using ks::engine::BackendError;
using ks::engine::choose_pipewire_format;
using ks::engine::kMaxOutputChannels;
using ks::engine::PipeWireDevice;
using ks::engine::PipeWireFormat;
using ks::engine::PipeWireRates;
using ks::engine::PipeWireSourceConfig;
using Chosen = std::expected<PipeWireFormat, BackendError>;

/// A sink with `channels` channels that supports `rates`.
PipeWireDevice sink(std::size_t channels, PipeWireRates rates) {
    PipeWireDevice device{
        .node_name = "sink",
        .description = "Sink",
        .positions = {},
        .rates = std::move(rates),
        .is_default = false,
    };
    for (std::size_t i = 0; i < channels; ++i) {
        device.positions.push_back(std::format("AUX{}", i));
    }
    return device;
}

PipeWireRates listed(std::uint32_t default_rate, std::vector<std::uint32_t> rates) {
    return {.default_rate = default_rate, .listed = std::move(rates), .lowest = 0, .highest = 0};
}

PipeWireRates range(std::uint32_t default_rate, std::uint32_t lowest, std::uint32_t highest) {
    return {.default_rate = default_rate, .listed = {}, .lowest = lowest, .highest = highest};
}

PipeWireSourceConfig asking(std::uint32_t channels, std::uint32_t rate, std::uint32_t period = 0) {
    return {.node_name = std::nullopt,
            .channels = channels,
            .sample_rate = rate,
            .period_frames = period};
}

/// The rate chosen for a stereo sink that supports `rates`, or 0 on failure.
std::uint32_t rate_for(PipeWireRates rates, std::uint32_t configured = 0) {
    const Chosen chosen = choose_pipewire_format(sink(2, std::move(rates)), asking(0, configured));
    return chosen ? chosen->sample_rate : 0;
}

/// The channel count chosen, or 0 on failure.
std::uint32_t channels_for(std::size_t sink_channels, std::uint32_t configured) {
    const Chosen chosen = choose_pipewire_format(sink(sink_channels, listed(48'000, {48'000})),
                                                 asking(configured, 0));
    return chosen ? chosen->channels : 0;
}

/// Whether choosing fails with `kind`.
bool refused(std::size_t sink_channels, std::uint32_t configured, BackendError::Kind kind) {
    const Chosen chosen = choose_pipewire_format(sink(sink_channels, listed(48'000, {48'000})),
                                                 asking(configured, 0));
    return !chosen && chosen.error().kind == kind;
}

} // namespace

TEST_CASE("PipeWire source: choosing the format", "[pipewire-backend]") {
    SECTION("the rate: 44.1 kHz if the sink has it, then 48 kHz, then the sink's default") {
        CHECK(rate_for(listed(48'000, {44'100, 48'000, 96'000})) == 44'100);
        CHECK(rate_for(listed(44'100, {44'100})) == 44'100);
        CHECK(rate_for(listed(96'000, {48'000, 96'000})) == 48'000);
        CHECK(rate_for(listed(96'000, {96'000})) == 96'000);
        CHECK(rate_for(listed(96'000, {192'000, 96'000, 88'200})) == 96'000);
        // A range includes its ends.
        CHECK(rate_for(range(48'000, 1, 384'000)) == 44'100);
        CHECK(rate_for(range(48'000, 44'100, 48'000)) == 44'100);
        CHECK(rate_for(range(96'000, 44'101, 192'000)) == 48'000);
        CHECK(rate_for(range(96'000, 88'200, 192'000)) == 96'000);
    }

    SECTION("a configured rate is used as it is") {
        CHECK(rate_for(listed(44'100, {44'100, 48'000}), 48'000) == 48'000);
        CHECK(rate_for(listed(44'100, {44'100}), 96'000) == 96'000);
    }

    SECTION("the channels: the sink's, or its first ones") {
        constexpr auto kMost = static_cast<std::uint32_t>(kMaxOutputChannels);
        CHECK(channels_for(4, 0) == 4);
        CHECK(channels_for(4, 4) == 4);
        CHECK(channels_for(4, 2) == 2);
        CHECK(channels_for(kMost, 0) == kMost);
        CHECK(channels_for(kMost + 1, 2) == 2);
    }

    SECTION("more channels than the sink has, or than the engine renders") {
        constexpr auto kMost = static_cast<std::uint32_t>(kMaxOutputChannels);
        CHECK(refused(2, 4, BackendError::Kind::OpenFailed));
        CHECK(refused(kMost + 1, 0, BackendError::Kind::TooManyChannels));
        CHECK(refused(kMost + 1, kMost + 1, BackendError::Kind::TooManyChannels));
    }

    SECTION("the period: the one configured, or 128 frames") {
        const PipeWireDevice device = sink(2, listed(48'000, {48'000}));
        const Chosen by_default = choose_pipewire_format(device, asking(0, 0));
        REQUIRE(by_default.has_value());
        CHECK(by_default->period_frames == 128);
        const Chosen configured = choose_pipewire_format(device, asking(0, 0, 64));
        REQUIRE(configured.has_value());
        CHECK(configured->period_frames == 64);
    }
}
