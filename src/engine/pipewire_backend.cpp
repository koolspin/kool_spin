// SPDX-License-Identifier: GPL-3.0-or-later
// Listing PipeWire's sinks, and the device source, on Linux.
#include <ks/engine/pipewire_backend.h>

#include "pipewire_connection.h"
#include "pipewire_stream.h"

#include <algorithm>
#include <expected>
#include <format>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace ks::engine {
namespace {

std::unexpected<BackendError> open_failed(std::string message) {
    return std::unexpected{
        BackendError{.kind = BackendError::Kind::OpenFailed, .message = std::move(message)}};
}

/// A new connection, once PipeWire has listed its sinks.
std::expected<std::shared_ptr<PipeWireConnection>, BackendError> connect_and_wait() {
    auto connection = PipeWireConnection::connect();
    if (!connection) {
        return connection;
    }
    if (auto listed = (*connection)->wait_for_sinks(); !listed) {
        return std::unexpected{std::move(listed.error())};
    }
    return connection;
}

} // namespace

std::expected<std::vector<PipeWireDevice>, BackendError> list_pipewire_devices() {
    const auto connection = connect_and_wait();
    if (!connection) {
        return std::unexpected{connection.error()};
    }
    std::vector<PipeWireDevice> devices;
    for (PipeWireSink& sink : (*connection)->sinks()) {
        devices.push_back(std::move(sink.device));
    }
    return devices;
}

/// The source's connection, replaced once it ends (requirements 5 and 6).
class PipeWireDeviceSource::Connection {
public:
    explicit Connection(std::shared_ptr<PipeWireConnection> current)
        : current_{std::move(current)} {}

    /// The sink, if it's there and its format is known. If the connection
    /// has ended, starts another, whose sinks a later call finds.
    std::optional<PipeWireSink> find(const std::string& node_name) {
        if (!current_ || current_->ended()) {
            current_.reset();
            current_ = PipeWireConnection::connect().value_or(nullptr);
            return std::nullopt;
        }
        return current_->find(node_name);
    }

    [[nodiscard]] const std::shared_ptr<PipeWireConnection>& current() const noexcept {
        return current_;
    }

private:
    /// None if there was no daemon to connect to.
    std::shared_ptr<PipeWireConnection> current_;
};

std::expected<std::unique_ptr<PipeWireDeviceSource>, BackendError>
PipeWireDeviceSource::create(const PipeWireSourceConfig& config) {
    auto connection = connect_and_wait();
    if (!connection) {
        return std::unexpected{std::move(connection.error())};
    }
    const std::vector<PipeWireSink> sinks = (*connection)->sinks();

    // Resolve the sink (requirement 4).
    PipeWireDevice device;
    if (config.node_name.has_value()) {
        // The name, whether or not a sink has it now.
        device.node_name = *config.node_name;
        const auto found = std::ranges::find_if(sinks, [&](const PipeWireSink& sink) {
            return sink.device.node_name == device.node_name;
        });
        if (found != sinks.end()) {
            device = found->device;
        }
    } else {
        if (sinks.empty()) {
            return open_failed("PipeWire has no output devices");
        }
        const auto marked = std::ranges::find_if(
            sinks, [](const PipeWireSink& sink) { return sink.device.is_default; });
        device = marked != sinks.end() ? marked->device : sinks.front().device;
    }
    return std::make_unique<PipeWireDeviceSource>(
        Key{}, config, std::make_unique<Connection>(std::move(*connection)), std::move(device));
}

PipeWireDeviceSource::PipeWireDeviceSource(Key /*key*/, PipeWireSourceConfig config,
                                           std::unique_ptr<Connection> connection,
                                           PipeWireDevice device)
    : config_{std::move(config)}, connection_{std::move(connection)}, device_{std::move(device)} {}

PipeWireDeviceSource::~PipeWireDeviceSource() = default;

bool PipeWireDeviceSource::available() {
    return connection_->find(device_.node_name).has_value();
}

std::expected<std::unique_ptr<AudioBackend>, BackendError>
PipeWireDeviceSource::open(RenderCore& core, DriverId driver) {
    const std::optional<PipeWireSink> sink = connection_->find(device_.node_name);
    if (!sink) {
        return open_failed(
            std::format("the output device {} isn't available",
                        device_.description.empty() ? device_.node_name : device_.description));
    }
    const std::expected<PipeWireFormat, BackendError> format =
        choose_pipewire_format(sink->device, config_);
    if (!format) {
        return std::unexpected{format.error()};
    }
    auto opened = open_pipewire_stream(connection_->current(), *sink, *format, core, driver);
    if (opened.has_value()) {
        // From now on, ask for this format, so that a sink that returns comes
        // back in the same one.
        config_.sample_rate = format->sample_rate;
        config_.channels = format->channels;
    }
    return opened;
}

const PipeWireDevice& PipeWireDeviceSource::device() const noexcept {
    return device_;
}

} // namespace ks::engine
