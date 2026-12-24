// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// What `--backend system`, the default, means
/// (specs/pipewire-default/spec.md requirements 1 to 5): PipeWire on Linux if
/// it can be used, and otherwise miniaudio's own choice.

#include <ks/engine/audio_backend.h>
#include <ks/engine/miniaudio_backend.h>

#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace ks::engine {

/// The backend that was chosen.
struct SystemChoice {
    /// "PipeWire", or miniaudio's name for its backend, such as "ALSA".
    std::string backend;
    /// Why PipeWire can't be used. Empty if it's used, and on systems other
    /// than Linux.
    std::string why_not_pipewire;

    bool operator==(const SystemChoice&) const = default;
};

/// The warning for a choice that fell back: "PipeWire can't be used (<why>):
/// playing through <backend>". Empty if there's nothing to warn of.
[[nodiscard]] std::string fallback_warning(const SystemChoice& choice);

/// A playback device, whichever backend listed it.
struct SystemDevice {
    /// For people.
    std::string name;
    bool is_default = false;

    bool operator==(const SystemDevice&) const = default;
};

struct SystemDeviceList {
    SystemChoice choice;
    /// In the order of the backend's own list.
    std::vector<SystemDevice> devices;
};

/// Lists the devices of PipeWire if it can be used, and otherwise those of
/// `fallback`. It falls back if there's no libpipewire that we can use, no
/// daemon to connect to, or no sink. A daemon that doesn't answer within 2 s
/// is OpenFailed.
[[nodiscard]] std::expected<SystemDeviceList, BackendError>
list_system_devices(MiniaudioBackends fallback = MiniaudioBackends::System);

struct SystemSourceConfig {
    /// The device, by its position in list_system_devices()'s list; none for
    /// the default device.
    std::optional<std::size_t> device = std::nullopt;
    /// 0: the backend's choice, as for these in PipeWireSourceConfig and
    /// MiniaudioSourceConfig.
    std::uint32_t channels = 0;
    std::uint32_t sample_rate = 0;
    std::uint32_t period_frames = 0;
    /// What to use if PipeWire can't be used.
    MiniaudioBackends fallback = MiniaudioBackends::System;
};

struct SystemSource {
    SystemChoice choice;
    std::unique_ptr<DeviceSource> source;
};

/// Chooses as list_system_devices() does, and creates that backend's source,
/// which it keeps: PipeWire going away later is a device loss. UnknownDevice
/// if the chosen backend doesn't list `config.device`.
[[nodiscard]] std::expected<SystemSource, BackendError>
create_system_source(const SystemSourceConfig& config);

} // namespace ks::engine
