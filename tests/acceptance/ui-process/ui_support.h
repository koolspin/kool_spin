// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Helpers for the ui-process acceptance tests (specs/ui-process/spec.md):
// kool_spin with a UI, the probe that stands in for ks-ui (ui_probe.cpp) and
// what it says, and a test that plays a UI started by hand.

#include <ks/ipc/messages.h>
#include <ks/ipc/state.h>

#include "logs_support.h"
#include "relaunch_support.h"
#include "restart_support.h"
#include <catch2/catch_test_macros.hpp>
#include <signal.h>
#include <sys/types.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#ifndef KS_UI_PROBE_PATH
#error "KS_UI_PROBE_PATH must name the ks_ui_probe executable"
#endif

namespace ks::ui_process::test {

using engine_restart::test::ask;
using engine_restart::test::Client;
using engine_restart::test::error_of;
using engine_restart::test::join;
using engine_restart::test::kRate;
using engine_restart::test::Playing;
using engine_restart::test::require;
using engine_restart::test::Session;
using engine_restart::test::SessionOptions;
using processes::test::Clock;
using processes::test::eventually;
using processes::test::Milliseconds;
using processes::test::Received;
using supervisor_crash::test::ended;
using supervisor_crash::test::Launch;
using Files = ipc::test::TempDir;
namespace msg = ipc::msg;

/// How long a test waits for something that takes well under a second: only a
/// hang reaches it.
inline constexpr Milliseconds kLong{30'000};

/// What kool_spin says when it stops restarting its UI.
inline constexpr std::string_view kGaveUp =
    "ks-ui keeps failing; not restarting it (kool_spin --ui tries again)";

/// The process IDs of the ks-uis that `log`, a kool_spin.log, says were
/// started, in order.
inline std::vector<pid_t> started_uis(const std::filesystem::path& log) {
    constexpr std::string_view kStarted = "started ks-ui (process ";
    std::vector<pid_t> pids;
    for (const std::string& line : logs::test::read_lines(log)) {
        if (const std::size_t at = line.find(kStarted); at != std::string::npos) {
            pids.push_back(static_cast<pid_t>(std::stol(line.substr(at + kStarted.size()))));
        }
    }
    return pids;
}

/// True if `log` has a line with `text`, at any level.
inline bool says(const std::filesystem::path& log, std::string_view text) {
    return std::ranges::any_of(logs::test::read_lines(log),
                               [text](const std::string& line) { return line.contains(text); });
}

/// The probe's folder. Its path is in the environment of whatever the test
/// starts from then on.
class ProbeFolder {
public:
    explicit ProbeFolder(std::string_view mode = "normal") {
        REQUIRE(!dir_.path().empty());
        // NOLINTNEXTLINE(concurrency-mt-unsafe): there's no other thread
        REQUIRE(::setenv("KS_UI_PROBE_DIR", dir_.path().c_str(), 1) == 0);
        set_mode(mode);
    }
    ProbeFolder(const ProbeFolder&) = delete;
    ProbeFolder& operator=(const ProbeFolder&) = delete;
    ProbeFolder(ProbeFolder&&) = delete;
    ProbeFolder& operator=(ProbeFolder&&) = delete;
    /// Leaves no probe behind: what kool_spin should have ended is killed.
    ~ProbeFolder() {
        for (const pid_t pid : started()) {
            if (!ended(pid)) {
                ::kill(pid, SIGKILL);
            }
        }
    }

    /// The mode of the probes that start from now on (ui_probe.cpp).
    void set_mode(std::string_view mode) const {
        const std::filesystem::path temporary = dir_.path() / "mode.new";
        std::ofstream{temporary} << mode << '\n';
        std::filesystem::rename(temporary, dir_.path() / "mode");
    }

    void cue() const { std::ofstream{dir_.path() / "cue"} << "go\n"; }

    [[nodiscard]] std::filesystem::path report() const { return dir_.path() / "report"; }

    /// What has happened so far, as "<pid> <event>".
    [[nodiscard]] std::vector<std::string> events() const {
        return logs::test::read_lines(dir_.path() / "events");
    }

    /// The process IDs of the probes to which `event` has happened, in order.
    [[nodiscard]] std::vector<pid_t> all(std::string_view event) const {
        std::vector<pid_t> pids;
        for (const std::string& line : events()) {
            std::istringstream in{line};
            pid_t pid = 0;
            in >> pid;
            std::string what;
            std::getline(in >> std::ws, what);
            if (pid > 0 && what == event) {
                pids.push_back(pid);
            }
        }
        return pids;
    }
    [[nodiscard]] std::vector<pid_t> started() const { return all("started"); }

    /// Waits until `event` has happened `count` times, and returns the process
    /// ID of the probe it happened to last.
    [[nodiscard]] pid_t wait_for(std::string_view event, std::size_t count = 1) const {
        CAPTURE(event, count);
        const bool happened = eventually([&] { return all(event).size() >= count; }, kLong);
        CAPTURE(events());
        REQUIRE(happened);
        return all(event).at(count - 1);
    }

    /// Kills probe `pid`, as a crash would.
    static void kill(pid_t pid) { REQUIRE(::kill(pid, SIGKILL) == 0); }

private:
    Files dir_;
};

/// kool_spin's options for a UI: `--ui`, with the probe as ks-ui, and `more`.
inline SessionOptions with_probe(const std::vector<std::string>& more = {}) {
    SessionOptions options;
    options.any_slot = true;
    options.supervisor = {"--ui", "--ui-program", KS_UI_PROBE_PATH};
    options.supervisor.insert(options.supervisor.end(), more.begin(), more.end());
    return options;
}

/// A client of `session` that has said Hello.
inline Client joined(const Session& session, std::string name = "tester") {
    std::expected<Client, std::string> client = join(session.dir(), std::move(name));
    CAPTURE(client.error_or(std::string{}));
    REQUIRE(client.has_value());
    return std::move(*client);
}

/// True if `answer` is a message of type `T`.
template <typename T>
bool holds(const std::optional<Received>& answer) {
    return answer && std::holds_alternative<T>(answer->message.body);
}

/// The refusal that a second UI gets while process `pid` is the UI.
inline msg::Error refusal(pid_t pid) {
    return msg::Error{.code = ipc::ErrorCode::Refused,
                      .text = std::format("another UI is running (process {})", pid)};
}

/// Clicks through `kool_spin --ui` for the session in `dir`, as a second
/// launch: its arguments.
inline std::vector<std::string> second_launch(const std::filesystem::path& dir) {
    return {"--runtime-dir", dir.string(), "--ui"};
}

} // namespace ks::ui_process::test
