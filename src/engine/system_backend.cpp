// SPDX-License-Identifier: GPL-3.0-or-later
#include <ks/engine/system_backend.h>

#include <ks/engine/audio_backend.h>
#include <ks/engine/miniaudio_backend.h>
#include <ks/engine/pipewire_backend.h>

#include <cstddef>
#include <expected>
#include <format>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace ks::engine {
namespace {

/// The chosen backend, and its devices.
struct Chosen {
    SystemChoice choice;
    std::vector<SystemDevice> devices;
    /// How PipeWire, or miniaudio, identifies each device: the other is empty.
    std::vector<std::string> pipewire_nodes;
    std::vector<DeviceKey> miniaudio_keys;
    bool pipewire = false;
};

/// The rule for listing and for creating (requirement 2).
std::expected<Chosen, BackendError> choose(MiniaudioBackends fallback) {
    Chosen chosen;
#ifdef __linux__
    std::expected<std::vector<PipeWireDevice>, BackendError> sinks = list_pipewire_devices();
    if (sinks.has_value() && !sinks->empty()) {
        chosen.choice.backend = "PipeWire";
        chosen.pipewire = true;
        for (PipeWireDevice& sink : *sinks) {
            chosen.devices.push_back(
                {.name = std::move(sink.description), .is_default = sink.is_default});
            chosen.pipewire_nodes.push_back(std::move(sink.node_name));
        }
        return chosen;
    }
    if (!sinks.has_value() && sinks.error().kind != BackendError::Kind::NoBackend) {
        return std::unexpected{std::move(sinks.error())};
    }
    chosen.choice.why_not_pipewire =
        sinks.has_value() ? "it has no output devices" : std::move(sinks.error().message);
#endif
    std::expected<OutputDeviceList, BackendError> listed = list_output_devices(fallback);
    if (!listed.has_value()) {
        return std::unexpected{std::move(listed.error())};
    }
    chosen.choice.backend = std::move(listed->backend);
    for (OutputDevice& device : listed->devices) {
        chosen.devices.push_back({.name = std::move(device.name), .is_default = device.is_default});
        chosen.miniaudio_keys.push_back(device.key);
    }
    return chosen;
}

} // namespace

std::string fallback_warning(const SystemChoice& choice) {
    if (choice.why_not_pipewire.empty()) {
        return {};
    }
    return std::format("PipeWire can't be used ({}): playing through {}", choice.why_not_pipewire,
                       choice.backend);
}

std::expected<SystemDeviceList, BackendError> list_system_devices(MiniaudioBackends fallback) {
    return choose(fallback).transform([](Chosen chosen) {
        return SystemDeviceList{.choice = std::move(chosen.choice),
                                .devices = std::move(chosen.devices)};
    });
}

std::expected<SystemSource, BackendError> create_system_source(const SystemSourceConfig& config) {
    std::expected<Chosen, BackendError> chosen = choose(config.fallback);
    if (!chosen.has_value()) {
        return std::unexpected{std::move(chosen.error())};
    }
    if (config.device && *config.device >= chosen->devices.size()) {
        return std::unexpected{
            BackendError{.kind = BackendError::Kind::UnknownDevice,
                         .message = std::format("device {} isn't listed; the backend lists {}",
                                                *config.device, chosen->devices.size())}};
    }
    SystemSource system{.choice = std::move(chosen->choice), .source = nullptr};
    if (chosen->pipewire) {
        PipeWireSourceConfig pipewire{.channels = config.channels,
                                      .sample_rate = config.sample_rate,
                                      .period_frames = config.period_frames};
        if (config.device) {
            pipewire.node_name = chosen->pipewire_nodes.at(*config.device);
        }
        auto source = PipeWireDeviceSource::create(pipewire);
        if (!source.has_value()) {
            return std::unexpected{std::move(source.error())};
        }
        system.source = std::move(*source);
        return system;
    }
    MiniaudioSourceConfig miniaudio{.backends = config.fallback,
                                    .channels = config.channels,
                                    .sample_rate = config.sample_rate,
                                    .period_frames = config.period_frames};
    if (config.device) {
        miniaudio.device = chosen->miniaudio_keys.at(*config.device);
    }
    auto source = MiniaudioDeviceSource::create(miniaudio);
    if (!source.has_value()) {
        return std::unexpected{std::move(source.error())};
    }
    system.source = std::move(*source);
    return system;
}

} // namespace ks::engine
