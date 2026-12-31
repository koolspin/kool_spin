// SPDX-License-Identifier: GPL-3.0-or-later
// Acceptance tests for specs/level-meter/spec.md: what the safety stage
// measures, and what the engine publishes of it (requirements 1 to 9).

#include <ks/client/controls.h>
#include <ks/client/session.h>
#include <ks/client/snapshot.h>
#include <ks/core/realtime.h>
#include <ks/engine/block.h>
#include <ks/engine/engine.h>
#include <ks/engine/mixer.h>
#include <ks/engine/offline.h>
#include <ks/engine/render_core.h>
#include <ks/engine/safety.h>
#include <ks/ipc/command.h>
#include <ks/ipc/seqlock.h>
#include <ks/ipc/state.h>

#include "../commands/test_support.h"
#include "../state-out/test_support.h"
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <numbers>
#include <span>
#include <type_traits>
#include <vector>

namespace {

using Catch::Approx;
using ks::engine::Block;
using ks::engine::BusMap;
using ks::engine::Graph;
using ks::engine::Meters;
using ks::engine::RenderCore;
using ks::engine::RenderResult;
using ks::engine::RenderStats;
using ks::engine::SafetyConfig;
using ks::engine::state_test::bits;
using ks::engine::state_test::EngineRig;
using ks::engine::state_test::IdTrack;
using ks::engine::state_test::kRate;
using ks::engine::state_test::read;
using ks::engine::state_test::real;
using ks::engine::test::bus_map;
using ks::engine::test::channel_cue;
using ks::engine::test::Client;
using ks::engine::test::deck_command;
using ks::engine::test::global_command;
using ks::engine::test::playing;
using ks::ipc::CommandType;
using ks::ipc::EngineState;
using ks::ipc::MeterState;
using std::chrono::milliseconds;

using Outputs = std::vector<std::vector<float>>;

constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();
constexpr float kInfinity = std::numeric_limits<float>::infinity();
/// No fade, and a limiter as in production.
constexpr SafetyConfig kNoFade{.fade = milliseconds{0}};

double db(double gain) {
    return 20.0 * std::log10(gain);
}

double gain_of(double decibels) {
    return std::pow(10.0, decibels / 20.0);
}

/// The first sample of a sine is 0, and it peaks at `peak`.
float sine(std::uint64_t frame, double peak, double hertz = 997.0) {
    return static_cast<float>(peak * std::sin(2.0 * std::numbers::pi * hertz *
                                              static_cast<double>(frame) / double{kRate}));
}

/// Writes value(frame, channel), counting frames from its first block, and keeps
/// what the render core tells it.
template <typename Value>
class Probe final : public Graph {
public:
    explicit Probe(Value value) : value_{value} {}

    void process(const Block& block) noexcept KS_NONBLOCKING override {
        for (std::size_t c = 0; c < block.channels.size(); ++c) {
            const std::span<float> channel = block.channels[c];
            for (std::size_t i = 0; i < block.frames; ++i) {
                channel[i] = value_(next_frame_ + i, c);
            }
        }
        next_frame_ += block.frames;
    }

    void rendered(const Block& /*block*/,
                  const RenderStats& stats) noexcept KS_NONBLOCKING override {
        meters_ = stats.meters;
    }

    /// After the last block.
    [[nodiscard]] const Meters& meters() const noexcept { return meters_; }
    [[nodiscard]] double level(std::size_t channel) const { return meters_.levels.at(channel); }

private:
    Value value_;
    std::uint64_t next_frame_ = 0;
    Meters meters_;
};

/// Renders the next `frames` frames of `core`, and returns them.
Outputs render(RenderCore& core, std::size_t frames, std::size_t channels = 2,
               std::uint32_t sample_rate = kRate, std::size_t block_frames = 128) {
    Outputs output(channels, std::vector<float>(frames));
    const std::vector<std::span<float>> views(output.begin(), output.end());
    REQUIRE(ks::engine::render_offline(
                core, {.sample_rate = sample_rate, .block_frames = block_frames, .start_time = {}},
                views) == frames);
    return output;
}

float loudest(const std::vector<float>& channel) {
    float found = 0.0F;
    for (const float sample : channel) {
        found = std::max(found, std::abs(sample));
    }
    return found;
}

/// What the engine has published.
MeterState published(EngineRig& rig) {
    return read(rig.state().meters);
}

/// An engine that takes commands.
struct Commanded {
    Commanded() { REQUIRE(rig.engine().attach(client.ring()).has_value()); }

    void send(const ks::engine::Command& command) { REQUIRE(client.send(command)); }

    void render(std::chrono::milliseconds time) {
        rig.render_blocks(static_cast<std::size_t>(time.count()) * kRate / 1'000 /
                          ks::engine::state_test::kBlock);
    }

    EngineRig rig;
    Client client;
};

/// The safety stage without the meter: a plain copy of what
/// specs/safety-stage/spec.md requirements 4 to 7 say, for two channels, with the
/// default configuration, and without a mute.
class PlainStage {
public:
    void process(float& left, float& right) {
        const bool non_finite = !std::isfinite(left) || !std::isfinite(right);
        left = std::isfinite(left) ? left : 0.0F;
        right = std::isfinite(right) ? right : 0.0F;
        if (non_finite) {
            position_ = 0;
        }
        const float fade = static_cast<float>(position_) / static_cast<float>(kFrames);
        left *= fade;
        right *= fade;
        const float peak = std::max(std::abs(left), std::abs(right));
        const double target =
            peak > ceiling_ ? static_cast<double>(ceiling_) / static_cast<double>(peak) : 1.0;
        if (target < gain_) {
            gain_ = target;
        } else {
            gain_ += (target - gain_) * release_;
            if (target == 1.0 && 1.0 - gain_ <= 1e-4) {
                gain_ = 1.0;
            }
        }
        left = std::clamp(left * static_cast<float>(gain_), -ceiling_, ceiling_);
        right = std::clamp(right * static_cast<float>(gain_), -ceiling_, ceiling_);
        position_ = std::min(position_ + 1, kFrames);
    }

private:
    static constexpr std::uint64_t kFrames = kRate / 100;
    float ceiling_ = static_cast<float>(gain_of(-1.0));
    double release_ = -std::expm1(-1.0 / (0.1 * double{kRate}));
    std::uint64_t position_ = 0;
    double gain_ = 1.0;
};

/// Loud and quiet passages, a NaN, and an infinity: something for every part of
/// the stage, and for each channel its own.
float rough(std::uint64_t frame, std::size_t channel) {
    if (frame == 30'011 && channel == 1) {
        return kNaN;
    }
    if (frame == 41'003 && channel == 0) {
        return -kInfinity;
    }
    const double peak = frame / 6'000 % 2 == 0 ? 1.7 : 0.3;
    return sine(frame, peak / static_cast<double>(channel + 1),
                311.0 + (97.0 * static_cast<double>(channel)));
}

/// The same, as what a Probe can take: a lambda, not a function's pointer.
constexpr auto kRough = [](std::uint64_t frame, std::size_t channel) {
    return rough(frame, channel);
};

} // namespace

TEST_CASE("Meter: what's measured", "[meter][engine]") {
    SECTION("each channel's peak, before the limiter") {
        Probe probe{[](std::uint64_t frame, std::size_t channel) {
            constexpr std::array<double, 4> kPeaks{0.1, 0.251189, 1.584893, 0.0};
            return sine(frame, std::span{kPeaks}[channel]);
        }};
        RenderCore core{probe};
        const Outputs output = render(core, kRate, 4);
        CHECK(db(probe.level(0)) == Approx(-20.0).margin(0.1));
        CHECK(db(probe.level(1)) == Approx(-12.0).margin(0.1));
        // Over the ceiling: the meter says by how much, and the output isn't.
        CHECK(db(probe.level(2)) == Approx(4.0).margin(0.1));
        CHECK(loudest(output.at(2)) <= static_cast<float>(gain_of(-1.0)) + 1e-6F);
        CHECK(probe.level(3) == 0.0);
        // Channels that the block doesn't have.
        for (std::size_t c = 4; c < ks::engine::kMaxOutputChannels; ++c) {
            CHECK(probe.level(c) == 0.0);
        }
        CHECK(probe.meters().limited_frames.at(0) == 0);
        CHECK(probe.meters().limited_frames.at(1) > 0);
        CHECK(probe.meters().limited_frames.at(1) == core.limited_frames());
    }

    SECTION("the main level counts") {
        Commanded engine;
        IdTrack track{std::uint64_t{kRate} * 5, 1, 0.25F};
        REQUIRE(engine.rig.engine().load(0, track.track()));
        engine.send(playing(0, true));
        engine.render(milliseconds{200});
        CHECK(real(published(engine.rig).main_left) == Approx(0.25).epsilon(1e-6));
        CHECK(real(published(engine.rig).main_right) == Approx(0.25).epsilon(1e-6));
        engine.send(global_command(CommandType::SetMainLevel, -6.0));
        engine.render(milliseconds{1'000});
        CHECK(real(published(engine.rig).main_left) == Approx(0.25 * gain_of(-6.0)).epsilon(1e-6));
    }

    SECTION("a mute's fade counts") {
        Probe probe{[](std::uint64_t, std::size_t) { return 0.5F; }};
        RenderCore core{probe};
        static_cast<void>(render(core, kRate / 2));
        CHECK(probe.level(0) == 0.5);
        core.set_muted(true);
        // The fade is much quicker than the meter's fall.
        static_cast<void>(render(core, kRate * 17 / 10));
        CHECK(db(probe.level(0)) == Approx(db(0.5) - 20.0).margin(0.1));
    }

    SECTION("NaN and infinity are silence") {
        Probe probe{[](std::uint64_t frame, std::size_t channel) {
            if (frame == 24'000 && channel == 0) {
                return kNaN;
            }
            return frame == 24'100 && channel == 1 ? kInfinity : 0.5F;
        }};
        RenderCore core{probe};
        static_cast<void>(render(core, 24'101));
        for (const std::size_t channel : {0U, 1U}) {
            CAPTURE(channel);
            // It has fallen since, but for no longer than the fade back in.
            CHECK(probe.level(channel) < 0.5);
            CHECK(probe.level(channel) > 0.5 * gain_of(-0.2));
        }
        static_cast<void>(render(core, 1'000));
        CHECK(probe.level(0) == 0.5);
        CHECK(probe.level(1) == 0.5);

        Probe broken{[](std::uint64_t, std::size_t) { return kNaN; }};
        RenderCore silent{broken};
        static_cast<void>(render(silent, 1'000));
        CHECK(broken.level(0) == 0.0);
    }
}

TEST_CASE("Meter: the fall", "[meter][engine]") {
    // One frame at full scale, then silence.
    Probe probe{[](std::uint64_t frame, std::size_t) { return frame == 0 ? 1.0F : 0.0F; }};
    RenderCore core{probe, kNoFade};

    SECTION("20 dB in 1.7 s, and then to nothing") {
        const std::uint32_t rate = GENERATE(44'100U, 96'000U);
        CAPTURE(rate);
        static_cast<void>(render(core, 1, 2, rate));
        CHECK(probe.level(0) == 1.0);
        static_cast<void>(render(core, std::size_t{rate} * 85 / 100, 2, rate));
        CHECK(db(probe.level(0)) == Approx(-10.0).margin(0.001));
        static_cast<void>(render(core, std::size_t{rate} * 85 / 100, 2, rate));
        CHECK(db(probe.level(0)) == Approx(-20.0).margin(0.001));
        CHECK(probe.level(1) == probe.level(0));
        // At -120 dB, after 10.2 s in all.
        static_cast<void>(render(core, std::size_t{rate} * 83 / 10, 2, rate));
        CHECK(probe.level(0) > 1e-6);
        static_cast<void>(render(core, std::size_t{rate} * 3 / 10, 2, rate));
        CHECK(probe.level(0) == 0.0);
    }

    SECTION("a new sample rate") {
        static_cast<void>(render(core, 1 + (44'100 * 85 / 100), 2, 44'100));
        static_cast<void>(render(core, std::size_t{96'000} * 85 / 100, 2, 96'000));
        CHECK(db(probe.level(0)) == Approx(-20.0).margin(0.001));
    }

    SECTION("a channel that's gone") {
        static_cast<void>(render(core, 64, 4));
        CHECK(probe.level(3) > 0.9);
        static_cast<void>(render(core, 64, 2));
        CHECK(probe.level(1) > 0.9);
        CHECK(probe.level(2) == 0.0);
        CHECK(probe.level(3) == 0.0);
    }
}

TEST_CASE("Meter: any block size", "[meter][engine]") {
    // After 1 frame, and then in the middle of everything.
    constexpr std::array<std::size_t, 4> kSteps{1, 6'100, 24'000, 20'000};
    std::vector<Meters> expected;
    for (const std::size_t block_frames : {128U, 1U, 37U, 512U}) {
        CAPTURE(block_frames);
        Probe probe{kRough};
        RenderCore core{probe};
        std::vector<Meters> found;
        for (const std::size_t step : kSteps) {
            static_cast<void>(render(core, step, 4, kRate, block_frames));
            found.push_back(probe.meters());
        }
        if (expected.empty()) {
            expected = found;
            CHECK(expected.back().levels.at(0) > 0.0);
            CHECK(expected.back().limited_frames.at(0) > 0);
        }
        // Bit for bit.
        CHECK(found == expected);
    }
}

TEST_CASE("Meter: the main output only", "[meter][engine]") {
    SECTION("not the headphones") {
        Commanded engine;
        IdTrack loud{std::uint64_t{kRate} * 10, 1, 0.8F};
        IdTrack quiet{std::uint64_t{kRate} * 10, 2, 0.1F};
        REQUIRE(engine.rig.engine().load(0, loud.track()));
        REQUIRE(engine.rig.engine().load(1, quiet.track()));
        // Deck 0 is only in the headphones, 6 dB up, and deck 1 only in the main
        // output.
        engine.send(deck_command(CommandType::SetFader, 0, 0.0));
        engine.send(deck_command(CommandType::SetTrim, 0, 6.0));
        engine.send(channel_cue(0, true));
        engine.render(milliseconds{100});
        engine.send(playing(0, true));
        engine.send(playing(1, true));
        engine.render(milliseconds{500});
        CHECK(engine.rig.core().limited_frames() > 0);
        CHECK(real(published(engine.rig).main_left) == Approx(0.1).epsilon(1e-6));
        CHECK(real(published(engine.rig).main_right) == Approx(0.1).epsilon(1e-6));
        CHECK(published(engine.rig).main_limited_frames == 0);

        // With the buses swapped, the main output is on the channels that the
        // headphones had, whose level falls from theirs.
        engine.send(bus_map(BusMap{.main = 2, .cue = 0}));
        REQUIRE(engine.rig.render() == RenderResult::Rendered);
        CHECK(real(published(engine.rig).main_left) > 1.0);
        CHECK(published(engine.rig).main_limited_frames > 0);
        engine.render(milliseconds{3'000});
        CHECK(real(published(engine.rig).main_left) == Approx(0.1).epsilon(1e-6));
        const std::uint64_t limited = published(engine.rig).main_limited_frames;
        engine.render(milliseconds{500});
        CHECK(published(engine.rig).main_limited_frames == limited);
    }

    SECTION("a device with one channel has none") {
        auto state = std::make_unique<EngineState>();
        ks::engine::Engine engine{*state};
        RenderCore core{engine};
        Client client;
        REQUIRE(engine.attach(client.ring()).has_value());
        IdTrack track{kRate, 1, 0.5F};
        REQUIRE(engine.load(0, track.track()));
        REQUIRE(client.send(playing(0, true)));
        static_cast<void>(render(core, kRate / 4, 1));
        const MeterState meters = read(state->meters);
        CHECK(meters.heartbeat > 0);
        CHECK(real(meters.main_left) == 0.0);
        CHECK(real(meters.main_right) == 0.0);
        // It does with two.
        static_cast<void>(render(core, kRate / 4, 2));
        CHECK(real(read(state->meters).main_left) == Approx(0.5).epsilon(1e-6));
    }
}

TEST_CASE("Meter: the output doesn't change", "[meter][engine]") {
    Probe probe{kRough};
    RenderCore core{probe};
    const Outputs output = render(core, kRate);
    CHECK(core.limited_frames() > 0);
    CHECK(core.non_finite_samples() == 2);
    PlainStage plain;
    std::size_t different = 0;
    for (std::size_t frame = 0; frame < kRate; ++frame) {
        float left = rough(frame, 0);
        float right = rough(frame, 1);
        plain.process(left, right);
        const bool same = std::bit_cast<std::uint32_t>(left) ==
                              std::bit_cast<std::uint32_t>(output.at(0).at(frame)) &&
                          std::bit_cast<std::uint32_t>(right) ==
                              std::bit_cast<std::uint32_t>(output.at(1).at(frame));
        different += same ? 0U : 1U;
    }
    CHECK(different == 0);
}

TEST_CASE("Meter: the block's layout", "[meter][layout]") {
    using ks::ipc::HealthState;
    using ks::ipc::Seqlock;
    STATIC_REQUIRE(std::is_standard_layout_v<MeterState>);
    STATIC_REQUIRE(std::is_trivially_copyable_v<MeterState>);
    STATIC_REQUIRE(sizeof(MeterState) == 32);
    STATIC_REQUIRE(offsetof(MeterState, heartbeat) == 0);
    STATIC_REQUIRE(offsetof(MeterState, main_left) == 8);
    STATIC_REQUIRE(offsetof(MeterState, main_right) == 16);
    STATIC_REQUIRE(offsetof(MeterState, main_limited_frames) == 24);
    // After the health block, and the last.
    STATIC_REQUIRE(ks::ipc::kEngineStateLayoutVersion == 4);
    STATIC_REQUIRE(std::is_same_v<decltype(EngineState::meters), Seqlock<MeterState>>);
    STATIC_REQUIRE(offsetof(EngineState, meters) ==
                   offsetof(EngineState, health) + sizeof(Seqlock<HealthState>));
    STATIC_REQUIRE(sizeof(EngineState) ==
                   offsetof(EngineState, meters) + sizeof(Seqlock<MeterState>));
    // One constant for the limiter's ceiling.
    STATIC_REQUIRE(ks::ipc::kOutputCeilingDb == -1.0);
    CHECK(SafetyConfig{}.ceiling_dbfs == ks::ipc::kOutputCeilingDb);
}

TEST_CASE("Meter: the client's copy", "[meter][client]") {
    namespace client = ks::client;
    const auto both = [](EngineState& state) {
        const client::Result<client::Snapshot> whole = client::Session::snapshot_from(state);
        REQUIRE(whole.has_value());
        client::Snapshot polled;
        REQUIRE(client::read_state(state, polled));
        return std::array{whole.value_or(client::Snapshot{}).meters, polled.meters};
    };

    SECTION("of what the engine publishes, once per block") {
        Commanded engine;
        IdTrack track{std::uint64_t{kRate} * 5, 1, 0.8F};
        REQUIRE(engine.rig.engine().load(0, track.track()));
        for (const client::MeterInfo& meters : both(engine.rig.state())) {
            CHECK(meters == client::MeterInfo{});
        }
        engine.send(playing(0, true));
        engine.send(deck_command(CommandType::SetTrim, 0, 6.0));
        engine.render(milliseconds{500});
        const MeterState block = published(engine.rig);
        CHECK(block.heartbeat == engine.rig.blocks());
        CHECK(ks::engine::state_test::sequence(engine.rig.state().meters) ==
              2 * engine.rig.blocks());
        for (const client::MeterInfo& meters : both(engine.rig.state())) {
            CHECK(meters.main_left == Approx(0.8 * gain_of(6.0)).epsilon(1e-6));
            CHECK(meters.main_right == Approx(0.8 * gain_of(6.0)).epsilon(1e-6));
            CHECK(meters.main_limited_frames == block.main_limited_frames);
            CHECK(meters.main_limited_frames == engine.rig.core().limited_frames());
            CHECK(meters.main_limited_frames > 0);
        }
    }

    SECTION("of anything else, as it is") {
        const auto state = std::make_unique<EngineState>();
        ks::ipc::SeqlockWriter<MeterState>{state->meters}.write(
            {.heartbeat = 1,
             .main_left = bits(std::numeric_limits<double>::quiet_NaN()),
             .main_right = bits(-std::numeric_limits<double>::infinity()),
             .main_limited_frames = ~std::uint64_t{0}});
        for (const client::MeterInfo& meters : both(*state)) {
            CHECK(std::isnan(meters.main_left));
            CHECK(meters.main_right == -std::numeric_limits<double>::infinity());
            CHECK(meters.main_limited_frames == ~std::uint64_t{0});
        }
    }
}
