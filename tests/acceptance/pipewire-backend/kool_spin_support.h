// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// kool_spin and its engine, started where a PrivatePipeWire's environment
// points them. Shared by the pipewire-backend and pipewire-default tests.

#include <ks/ipc/runtime_dir.h>

#include "pipewire_support.h"
#include <catch2/catch_test_macros.hpp>
#include <sys/types.h>

#include <csignal>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <system_error>
#include <vector>

namespace ks::pipewire::test {

inline std::string contents(const std::filesystem::path& path) {
    std::ifstream file{path, std::ios::binary};
    return {std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{}};
}

/// kool_spin in a folder of its own, with these options for the engine.
class KoolSpin {
public:
    KoolSpin(const std::filesystem::path& dir, const std::vector<std::string>& engine_args)
        : dir_{dir}, reaper_{dir / "runtime"} {
        std::filesystem::create_directories(dir_);
        std::vector<std::string> args{"--runtime-dir",
                                      (dir_ / "runtime").string(),
                                      "--log-dir",
                                      (dir_ / "logs").string(),
                                      "--state-dir",
                                      (dir_ / "state").string(),
                                      "--engine",
                                      std::string{processes::test::kEnginePath},
                                      "--"};
        args.insert(args.end(), engine_args.begin(), engine_args.end());
        process_ =
            PrivatePipeWire::launch(processes::test::kKoolSpinPath, args, dir_ / "output.txt");
        process_.stop_with(SIGTERM);
        REQUIRE(process_.pid() > 0);
    }

    /// Everything it, and its engine, have logged and printed.
    [[nodiscard]] std::string log() const {
        std::string all = contents(dir_ / "output.txt");
        std::error_code error;
        for (const auto& entry :
             std::filesystem::recursive_directory_iterator{dir_ / "logs", error}) {
            if (entry.is_regular_file()) {
                all += contents(entry.path());
            }
        }
        return all;
    }

    /// The files mapped by the engine: the libraries it has loaded.
    [[nodiscard]] std::string engine_maps() const {
        const std::optional<pid_t> pid =
            processes::test::lock_holder(dir_ / "runtime", ks::ipc::kEngineLockName);
        return pid ? contents(std::format("/proc/{}/maps", *pid)) : std::string{};
    }

    /// Its runtime directory, for ks-play.
    [[nodiscard]] std::filesystem::path runtime_dir() const { return dir_ / "runtime"; }

private:
    std::filesystem::path dir_;
    processes::test::EngineReaper reaper_;
    Process process_;
};

} // namespace ks::pipewire::test
