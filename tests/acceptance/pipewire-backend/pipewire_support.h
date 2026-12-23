// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Shared by the pipewire-backend acceptance tests on Linux: a private PipeWire
// daemon with WirePlumber 0.4, null sinks that come and go, recordings of what
// reaches a sink, and a graph that puts a different level on each output.
//
// The daemon lives in a temporary directory, and the environment the fixture
// sets points this process, and every process it starts, at that directory.
// The sinks are made and inspected with PipeWire's own tools.

#include <ks/core/realtime.h>
#include <ks/engine/audio_backend.h>
#include <ks/engine/block.h>
#include <ks/engine/render_core.h>

#include "processes_support.h"
#include "segments_support.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ks::pipewire::test {

using ks::processes::test::Clock;
using ks::processes::test::eventually;
using ks::processes::test::Milliseconds;
using ks::processes::test::Process;

/// Long enough that missing it means a hang, not a slow machine.
inline constexpr Milliseconds kHang{30'000};

/// What a program did.
struct Ran {
    /// Its exit status, or nothing if it was still running after kHang, and
    /// was killed.
    std::optional<int> status;
    /// Its standard output and error.
    std::string output;
};

/// A null sink to create.
struct SinkSpec {
    std::string name;
    std::string description;
    /// Its channels' positions, separated by spaces.
    std::string positions;
    /// The only rate it supports; 0 for any.
    std::uint32_t rate = 0;
};

/// A private PipeWire daemon and WirePlumber. Skips the test, or fails it if
/// KS_REQUIRE_PIPEWIRE is 1, where they aren't installed. One at a time.
class PrivatePipeWire {
public:
    /// Starts both, and waits until they answer.
    PrivatePipeWire();
    PrivatePipeWire(const PrivatePipeWire&) = delete;
    PrivatePipeWire& operator=(const PrivatePipeWire&) = delete;
    PrivatePipeWire(PrivatePipeWire&&) = delete;
    PrivatePipeWire& operator=(PrivatePipeWire&&) = delete;
    /// Stops both, and restores the environment.
    ~PrivatePipeWire();

    /// Creates a null sink, and waits until it's there.
    void add_sink(const SinkSpec& sink);
    /// Destroys the sink named `name`, as unplugging it does.
    void remove_sink(const std::string& name);
    /// Makes `name` the default sink, and waits until it is.
    void set_default(const std::string& name);

    /// The object ID of the node named `name`, if there is one.
    [[nodiscard]] std::optional<std::string> node_id(const std::string& name);
    /// The rate the graph runs at under `name`; nothing if it isn't running.
    [[nodiscard]] std::optional<std::uint32_t> graph_rate(const std::string& name);

    /// Kills the daemon, which also ends WirePlumber, and every sink.
    void kill();
    /// Starts both again after kill(), with no sinks.
    void start();
    /// Stops the daemon answering, and lets it go on.
    void freeze() const;
    void thaw() const;

    /// Runs `program`, found in PATH, to its end.
    [[nodiscard]] Ran run(std::string_view program, const std::vector<std::string>& args);
    /// Starts `program` with its output in `output`.
    [[nodiscard]] static Process launch(std::string_view program,
                                        const std::vector<std::string>& args,
                                        const std::filesystem::path& output);

    /// Its temporary directory, for a test's own files too.
    [[nodiscard]] const std::filesystem::path& dir() const noexcept { return dir_.path(); }

private:
    void set_environment(const std::string& name, const std::optional<std::string>& value);
    [[nodiscard]] std::string logs() const;

    ks::ipc::test::TempDir dir_;
    /// The environment as it was.
    std::map<std::string, std::optional<std::string>> saved_;
    Process daemon_;
    Process manager_;
    int runs_ = 0;
};

/// Records what reaches a sink, from its monitor.
class Recorder {
public:
    /// Starts recording the sink named `sink`, whose channels are at
    /// `positions`, separated by spaces, at `rate`. That has to be the graph's
    /// rate: resampling would overshoot where the sound starts.
    Recorder(PrivatePipeWire& pipewire, const std::string& sink, std::string positions,
             std::uint32_t rate = 44'100);

    /// Waits until at least `duration` more has been recorded. False if it
    /// hasn't within kHang.
    [[nodiscard]] bool record_for(Milliseconds duration);

    /// Stops, and returns each channel's largest absolute sample. Empty if
    /// the recording couldn't be read.
    [[nodiscard]] std::vector<float> stop();

private:
    std::filesystem::path path_;
    std::size_t channels_;
    std::uint32_t rate_;
    Process process_;
};

/// Writes a constant level to each output: 0.1, 0.2, 0.3, and so on.
class LevelsGraph final : public engine::Graph {
public:
    void process(const engine::Block& block) noexcept KS_NONBLOCKING override {
        float level = 0.0F;
        for (const std::span<float> channel : block.channels) {
            level += 0.1F;
            std::ranges::fill(channel.first(block.frames), level);
        }
    }
};

/// Writes 60 s of LevelsGraph's levels, on 4 channels, as a 32-bit float WAV
/// file at 48 kHz, the private daemon's rate.
void write_levels(const std::filesystem::path& path);

/// Whether each channel peaks within 0.01 dB of LevelsGraph's level for it.
[[nodiscard]] bool has_levels(std::span<const float> peaks);

/// The error's message, or nothing if there's no error.
template <typename T>
std::string error_text(const std::expected<T, engine::BackendError>& result) {
    return result.has_value() ? std::string{} : result.error().message;
}

} // namespace ks::pipewire::test
