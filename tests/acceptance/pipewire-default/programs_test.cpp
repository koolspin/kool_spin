// SPDX-License-Identifier: GPL-3.0-or-later
// Acceptance tests for specs/pipewire-default/spec.md: the default backend in
// kool_spin's engine and ks-harness (requirements 3, 4, and 6), and the
// real-time check while the sink is gone (requirement 10).

#include "kool_spin_support.h"
#include "pipewire_support.h"
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace {

using Catch::Matchers::ContainsSubstring;
using Catch::Matchers::StartsWith;
using ks::pipewire::test::eventually;
using ks::pipewire::test::kHang;
using ks::pipewire::test::KoolSpin;
using ks::pipewire::test::PrivatePipeWire;
using ks::pipewire::test::Ran;

constexpr std::string_view kWarning = "PipeWire can't be used (";
constexpr std::string_view kThroughAlsa = "): playing through ALSA";

void add_sinks(PrivatePipeWire& pipewire) {
    pipewire.add_sink({.name = "ks-a", .description = "Sink A", .positions = "FL FR"});
    pipewire.add_sink({.name = "ks-b", .description = "Sink B", .positions = "FL FR RL RR"});
}

std::size_t count(std::string_view text, std::string_view part) {
    std::size_t found = 0;
    for (std::size_t at = text.find(part); at != std::string_view::npos;
         at = text.find(part, at + part.size())) {
        ++found;
    }
    return found;
}

/// Waits until kool_spin's log has `text`.
bool logs(const KoolSpin& kool_spin, std::string_view text) {
    return eventually([&] { return kool_spin.log().contains(text); }, kHang);
}

} // namespace

TEST_CASE("System backend: the programs use PipeWire", "[pipewire-default]") {
    PrivatePipeWire pipewire;
    add_sinks(pipewire);
    pipewire.set_default("ks-a");
    // `--backend system` is the same as no --backend.
    const std::vector<std::string> backend =
        GENERATE(std::vector<std::string>{}, std::vector<std::string>{"--backend", "system"});

    std::vector<std::string> list{"--list-devices"};
    list.insert(list.end(), backend.begin(), backend.end());
    const Ran listed = pipewire.run(KS_HARNESS_PATH, list);
    CHECK(listed.status == 0);
    // Its standard error is in there too, and has nothing.
    CHECK(listed.output == "Output devices on PipeWire:\n"
                           "  0: Sink A (default)\n"
                           "  1: Sink B\n");

    std::vector<std::string> play{"--device", "1"};
    play.insert(play.end(), backend.begin(), backend.end());
    const KoolSpin kool_spin{pipewire.dir() / "ks", play};
    const bool plays = logs(kool_spin, "output playing on a device at 44100 Hz, 4 channels");
    CAPTURE(kool_spin.log());
    REQUIRE(plays);
    CHECK(eventually([&] { return pipewire.graph_rate("ks-b") == 44'100U; }, kHang));
    CHECK_FALSE(kool_spin.log().contains(kWarning));
}

TEST_CASE("System backend: the programs say why they fall back", "[pipewire-default]") {
    // PrivatePipeWire's environment has no PulseAudio, and an ALSA whose only
    // device plays into nothing.
    PrivatePipeWire pipewire;
    pipewire.kill();

    const Ran listed = pipewire.run(KS_HARNESS_PATH, {"--list-devices"});
    CAPTURE(listed.output);
    CHECK(listed.status == 0);
    CHECK(count(listed.output, kWarning) == 1);
    CHECK_THAT(listed.output, ContainsSubstring(std::string{kThroughAlsa}));
    CHECK_THAT(listed.output, ContainsSubstring("Output devices on ALSA:\n  0: "));

    const KoolSpin kool_spin{pipewire.dir() / "ks", {}};
    const bool plays = logs(kool_spin, "output playing on a device");
    const std::string log = kool_spin.log();
    CAPTURE(log);
    REQUIRE(plays);
    CHECK(count(log, " warning " + std::string{kWarning}) == 1);
    CHECK_THAT(log, ContainsSubstring(std::string{kThroughAlsa}));

    // --backend pipewire doesn't fall back.
    const Ran asked = pipewire.run(KS_HARNESS_PATH, {"--list-devices", "--backend", "pipewire"});
    CAPTURE(asked.output);
    CHECK(asked.status == 1);
    CHECK_FALSE(asked.output.contains(kWarning));
}

TEST_CASE("System backend: a device that isn't listed is a usage error", "[pipewire-default]") {
    PrivatePipeWire pipewire;
    add_sinks(pipewire);

    const Ran harness = pipewire.run(KS_HARNESS_PATH, {"--device", "2", "no-such.harness"});
    CHECK(harness.status == 2);
    CHECK_THAT(harness.output, StartsWith("ks-harness: device 2 isn't listed"));

    const KoolSpin kool_spin{pipewire.dir() / "ks", {"--device", "2"}};
    const bool refused = logs(kool_spin, "ks-engine exited with status 2");
    CAPTURE(kool_spin.log());
    CHECK(refused);
    CHECK_THAT(kool_spin.log(),
               ContainsSubstring(" error device 2 isn't listed; the backend lists 2"));
    CHECK_FALSE(kool_spin.log().contains(kWarning));
}

TEST_CASE("Health: real-time priority while the sink is gone", "[pipewire-default]") {
    PrivatePipeWire pipewire;
    pipewire.add_sink({.name = "ks-a", .description = "Sink A", .positions = "FL FR"});
    const KoolSpin kool_spin{pipewire.dir() / "ks", {}};
    /// Waits until `ks-play health` prints one of `readings`.
    const auto reads = [&](const std::vector<std::string_view>& readings) {
        std::string last;
        const bool found = eventually(
            [&] {
                last = pipewire
                           .run(KS_PLAY_PATH,
                                {"--runtime-dir", kool_spin.runtime_dir().string(), "health"})
                           .output;
                return std::ranges::any_of(
                    readings, [&](std::string_view reading) { return last.contains(reading); });
            },
            kHang);
        CAPTURE(last, kool_spin.log());
        CHECK(found);
        return found;
    };
    // Whether it's real-time while it plays depends on the machine's limits.
    const std::vector<std::string_view> known{" realtime=0 ", " realtime=1 "};
    REQUIRE(reads(known));
    const std::size_t warned = count(kool_spin.log(), "the audio thread isn't real-time");

    pipewire.remove_sink("ks-a");
    REQUIRE(reads({" realtime=unknown policy=unknown "}));

    pipewire.add_sink({.name = "ks-a", .description = "Sink A", .positions = "FL FR"});
    REQUIRE(reads(known));
    CHECK(count(kool_spin.log(), "the audio thread isn't real-time") == warned);
    CHECK_FALSE(kool_spin.log().contains("real-time priority is fine again"));
}
