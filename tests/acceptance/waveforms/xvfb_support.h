// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// A display for the waveforms acceptance tests that draw (specs/waveforms/
// spec.md requirement 27). On Linux, a private Xvfb with Mesa's software
// driver, which Qt's offscreen platform needs to have a graphics context at
// all. On macOS, nothing: Metal draws into an image without a display, but into
// a window only if it's Cocoa's, so Qt draws the offscreen one in software.

#include "processes_support.h"
#include "segments_support.h"
#include <catch2/catch_test_macros.hpp>
#include <unistd.h>

#include <algorithm>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>

namespace ks::waveforms::test {

/// The environment, with changes that end with this.
class Environment {
public:
    Environment() = default;
    Environment(const Environment&) = delete;
    Environment& operator=(const Environment&) = delete;
    Environment(Environment&&) = delete;
    Environment& operator=(Environment&&) = delete;
    ~Environment() {
        for (const auto& [name, value] : saved_) {
            apply(name, value);
        }
    }

    void set(const std::string& name, const std::optional<std::string>& value) {
        saved_.try_emplace(name, get(name));
        apply(name, value);
    }

    [[nodiscard]] static std::optional<std::string> get(const std::string& name) {
        // NOLINTNEXTLINE(concurrency-mt-unsafe): nothing changes it meanwhile
        const char* const value = std::getenv(name.c_str());
        return value == nullptr ? std::nullopt : std::optional<std::string>{value};
    }

private:
    static void apply(const std::string& name, const std::optional<std::string>& value) {
        // NOLINTBEGIN(concurrency-mt-unsafe): the test has no other thread
        if (value) {
            ::setenv(name.c_str(), value->c_str(), 1);
        } else {
            ::unsetenv(name.c_str());
        }
        // NOLINTEND(concurrency-mt-unsafe)
    }

    std::map<std::string, std::optional<std::string>> saved_;
};

/// Skips a test that needs pictures of the waveforms in the window, where none
/// can be drawn out of sight: on macOS. The renderer's tests, which draw into an
/// image, run there.
inline void needs_waveforms_in_window() {
#ifdef __APPLE__
    SKIP("macOS draws the waveforms only in a window that can be seen");
#endif
}

/// A display that nobody sees, for whatever starts after it. Skips the test
/// where Xvfb isn't installed, or fails it if KS_REQUIRE_XVFB is 1.
class PrivateDisplay {
public:
    PrivateDisplay() {
        environment_.set("QT_QPA_PLATFORM", "offscreen");
#ifdef __linux__
        // Without it, Qt Quick draws in software on that platform.
        environment_.set("QT_QUICK_BACKEND", "rhi");
        if (!installed()) {
            if (Environment::get("KS_REQUIRE_XVFB") == "1") {
                FAIL("KS_REQUIRE_XVFB=1, but Xvfb isn't installed");
            }
            SKIP("needs Xvfb, which isn't installed");
        }
        // Xvfb picks a free display, and writes its number once it's ready.
        const std::filesystem::path number = dir_.path() / "display";
        server_ = processes::test::start(
            "/bin/sh", {"-c",
                        "exec Xvfb -displayfd 3 -screen 0 1920x1080x24 -nolisten tcp "
                        "3>\"$0\" </dev/null >\"$1\" 2>&1",
                        number.string(), (dir_.path() / "log").string()});
        REQUIRE(server_.pid() > 0);
        server_.stop_with(SIGTERM);
        std::string display;
        const bool ready = processes::test::eventually(
            [&] {
                std::ifstream in{number};
                return std::getline(in, display) && !in.eof() && !display.empty();
            },
            processes::test::Milliseconds{30'000});
        REQUIRE(ready);
        environment_.set("DISPLAY", ":" + display);
        environment_.set("WAYLAND_DISPLAY", std::nullopt);
        environment_.set("XAUTHORITY", std::nullopt);
        environment_.set("LIBGL_ALWAYS_SOFTWARE", "1");
#endif
    }

private:
#ifdef __linux__
    static bool installed() {
        const std::string path = Environment::get("PATH").value_or("");
        return std::ranges::any_of(std::views::split(path, ':'), [](auto&& part) {
            const std::filesystem::path file =
                std::filesystem::path{std::string_view{part}} / "Xvfb";
            return ::access(file.c_str(), X_OK) == 0;
        });
    }

    ipc::test::TempDir dir_;
    processes::test::Process server_;
#endif
    Environment environment_;
};

} // namespace ks::waveforms::test
