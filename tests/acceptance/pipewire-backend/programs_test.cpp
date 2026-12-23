// SPDX-License-Identifier: GPL-3.0-or-later
// Acceptance tests for specs/pipewire-backend/spec.md: --backend pipewire in
// ks-engine, under kool_spin, and in ks-harness (requirements 2 and 17).

#include <ks/ipc/runtime_dir.h>

#include "pipewire_support.h"
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <csignal>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;
using Catch::Matchers::ContainsSubstring;
using ks::pipewire::test::eventually;
using ks::pipewire::test::kHang;
using ks::pipewire::test::PrivatePipeWire;
using ks::pipewire::test::Ran;
using ks::processes::test::EngineReaper;
using ks::processes::test::kEnginePath;
using ks::processes::test::kKoolSpinPath;
using ks::processes::test::lock_holder;
using ks::processes::test::Process;

std::string contents(const fs::path& path) {
    std::ifstream file{path, std::ios::binary};
    return {std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{}};
}

/// kool_spin in a folder of its own, with these options for the engine.
class KoolSpin {
public:
    KoolSpin(const fs::path& dir, const std::vector<std::string>& engine_args)
        : dir_{dir}, reaper_{dir / "runtime"} {
        fs::create_directories(dir_);
        std::vector<std::string> args{"--runtime-dir",
                                      (dir_ / "runtime").string(),
                                      "--log-dir",
                                      (dir_ / "logs").string(),
                                      "--state-dir",
                                      (dir_ / "state").string(),
                                      "--engine",
                                      std::string{kEnginePath},
                                      "--"};
        args.insert(args.end(), engine_args.begin(), engine_args.end());
        process_ = PrivatePipeWire::launch(kKoolSpinPath, args, dir_ / "output.txt");
        process_.stop_with(SIGTERM);
        REQUIRE(process_.pid() > 0);
    }

    /// Everything it, and its engine, have logged and printed.
    [[nodiscard]] std::string log() const {
        std::string all = contents(dir_ / "output.txt");
        std::error_code error;
        for (const auto& entry : fs::recursive_directory_iterator{dir_ / "logs", error}) {
            if (entry.is_regular_file()) {
                all += contents(entry.path());
            }
        }
        return all;
    }

    /// The files mapped by the engine: the libraries it has loaded.
    [[nodiscard]] std::string engine_maps() const {
        const std::optional<pid_t> pid = lock_holder(dir_ / "runtime", ks::ipc::kEngineLockName);
        return pid ? contents(std::format("/proc/{}/maps", *pid)) : std::string{};
    }

private:
    fs::path dir_;
    EngineReaper reaper_;
    Process process_;
};

void add_sinks(PrivatePipeWire& pipewire) {
    // Device 1 in order of name, though it's created first.
    pipewire.add_sink({.name = "ks-b", .description = "Sink B", .positions = "FL FR RL RR"});
    pipewire.add_sink({.name = "ks-a", .description = "Sink A", .positions = "FL FR"});
}

} // namespace

TEST_CASE("PipeWire: ks-engine --backend pipewire", "[pipewire-backend]") {
    PrivatePipeWire pipewire;
    add_sinks(pipewire);

    SECTION("plays on the device it's given") {
        const KoolSpin kool_spin{pipewire.dir() / "ks", {"--backend", "pipewire", "--device", "1"}};
        const bool plays = eventually(
            [&] {
                return kool_spin.log().contains(
                    "output playing on a device at 44100 Hz, 4 channels");
            },
            kHang);
        CAPTURE(kool_spin.log());
        REQUIRE(plays);
        CHECK(pipewire.node_id("kool_spin").has_value());
        CHECK(eventually([&] { return pipewire.graph_rate("ks-b") == 44'100U; }, kHang));
        CHECK_FALSE(pipewire.graph_rate("ks-a").has_value());
    }

    SECTION("isn't linked to libpipewire: another backend doesn't load it") {
        const KoolSpin kool_spin{pipewire.dir() / "ks", {"--backend", "null"}};
        const bool plays = eventually(
            [&] { return kool_spin.log().contains("output playing on a device"); }, kHang);
        CAPTURE(kool_spin.log());
        REQUIRE(plays);
        const std::string maps = kool_spin.engine_maps();
        REQUIRE_THAT(maps, ContainsSubstring("ks-engine"));
        CHECK_FALSE(maps.contains("libpipewire"));
    }
}

TEST_CASE("PipeWire: ks-harness --list-devices", "[pipewire-backend]") {
    PrivatePipeWire pipewire;
    add_sinks(pipewire);
    pipewire.set_default("ks-b");
    const Ran listed = pipewire.run(KS_HARNESS_PATH, {"--list-devices", "--backend", "pipewire"});
    CHECK(listed.status == 0);
    CHECK(listed.output == "Output devices on PipeWire:\n"
                           "  0: Sink A\n"
                           "  1: Sink B (default)\n");
}
