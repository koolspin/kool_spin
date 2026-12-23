// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// Playing through a sink with PipeWire, on Linux: listing the sinks, choosing
/// one, noticing when it goes, and reopening it when it returns
/// (specs/pipewire-backend/spec.md). On other systems, everything that needs
/// PipeWire returns NoBackend.

#include <ks/engine/audio_backend.h>
#include <ks/engine/render_core.h>

#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace ks::engine {

/// The period asked for when none is configured, in frames (requirement 7).
inline constexpr std::uint32_t kPipeWirePeriodFrames = 128;

/// The sample rates a sink supports: those listed, or a range.
struct PipeWireRates {
    /// The sink's own choice.
    std::uint32_t default_rate = 0;
    /// Every rate it supports, if it lists them. Empty: the range applies.
    std::vector<std::uint32_t> listed;
    std::uint32_t lowest = 0;
    std::uint32_t highest = 0;

    bool operator==(const PipeWireRates&) const = default;
};

/// A sink, as PipeWire describes it (requirement 3).
struct PipeWireDevice {
    /// Identifies it: the same after it's unplugged and plugged back in.
    std::string node_name;
    /// For people; the node name if the sink has none.
    std::string description;
    /// The positions of its channels, in order, by PipeWire's names: "FL",
    /// "AUX0".
    std::vector<std::string> positions;
    PipeWireRates rates;
    /// PipeWire's default sink.
    bool is_default = false;

    bool operator==(const PipeWireDevice&) const = default;
};

/// PipeWire's sinks, sorted by node name. NoBackend without PipeWire, or a
/// daemon to connect to; OpenFailed if the daemon doesn't answer within 2 s.
[[nodiscard]] std::expected<std::vector<PipeWireDevice>, BackendError> list_pipewire_devices();

struct PipeWireSourceConfig {
    /// The sink, by its node name; none to resolve the default sink when the
    /// source is created.
    std::optional<std::string> node_name = std::nullopt;
    /// 0: the sink's own channel count.
    std::uint32_t channels = 0;
    /// 0: 44.1 kHz, 48 kHz, or the sink's default, the first it supports.
    std::uint32_t sample_rate = 0;
    /// 0: kPipeWirePeriodFrames.
    std::uint32_t period_frames = 0;
};

/// What a stream plays at.
struct PipeWireFormat {
    std::uint32_t sample_rate = 0;
    /// The sink's first `channels` channels.
    std::uint32_t channels = 0;
    std::uint32_t period_frames = 0;

    bool operator==(const PipeWireFormat&) const = default;
};

/// The format to open `device` in (requirement 7). OpenFailed if `config`
/// asks for more channels than it has; TooManyChannels if the format would
/// have more than kMaxOutputChannels.
[[nodiscard]] std::expected<PipeWireFormat, BackendError>
choose_pipewire_format(const PipeWireDevice& device, const PipeWireSourceConfig& config);

/// Opens one sink with PipeWire, and recognises it when it returns
/// (requirements 4 to 8). Used from the control thread.
class PipeWireDeviceSource final : public DeviceSource {
    /// The connection to PipeWire, and what it has said.
    class Connection;
    /// Lets create() use the constructor, and nothing else.
    struct Key {
        explicit Key() = default;
    };

public:
    /// Connects to PipeWire and resolves the sink: the configured name,
    /// whether or not a sink has it now, or else the default sink, or else
    /// the first. NoBackend as list_pipewire_devices(); OpenFailed with no
    /// name and no sinks, or if the daemon doesn't answer within 2 s.
    [[nodiscard]] static std::expected<std::unique_ptr<PipeWireDeviceSource>, BackendError>
    create(const PipeWireSourceConfig& config);

    PipeWireDeviceSource(Key key, PipeWireSourceConfig config,
                         std::unique_ptr<Connection> connection, PipeWireDevice device);

    PipeWireDeviceSource(const PipeWireDeviceSource&) = delete;
    PipeWireDeviceSource& operator=(const PipeWireDeviceSource&) = delete;
    PipeWireDeviceSource(PipeWireDeviceSource&&) = delete;
    PipeWireDeviceSource& operator=(PipeWireDeviceSource&&) = delete;
    ~PipeWireDeviceSource() override;

    /// Whether the sink is there and its format known, from what PipeWire has
    /// said already: it never waits. If the connection has ended, it's false,
    /// and this starts another unless one is in progress.
    [[nodiscard]] bool available() override;

    /// Opens the sink, not started, to render through `core` as `driver`: as
    /// configured until a stream has opened through this source, and at the
    /// first one's rate and channel count after that. OpenFailed, opening
    /// nothing, if the sink isn't available.
    std::expected<std::unique_ptr<AudioBackend>, BackendError> open(RenderCore& core,
                                                                    DriverId driver) override;

    /// The resolved sink, as it was when the source was created. Only its
    /// node name is set if no sink had the configured one.
    [[nodiscard]] const PipeWireDevice& device() const noexcept;

private:
    PipeWireSourceConfig config_;
    std::unique_ptr<Connection> connection_;
    PipeWireDevice device_;
};

} // namespace ks::engine
