// SPDX-License-Identifier: GPL-3.0-or-later
// PipeWire is only on Linux: elsewhere, what needs it returns NoBackend
// (specs/pipewire-backend/spec.md requirement 1).
#include <ks/engine/pipewire_backend.h>

#include <expected>
#include <memory>
#include <utility>
#include <vector>

namespace ks::engine {
namespace {

std::unexpected<BackendError> not_here() {
    return std::unexpected{BackendError{.kind = BackendError::Kind::NoBackend,
                                        .message = "PipeWire is only available on Linux"}};
}

} // namespace

class PipeWireDeviceSource::Connection {};

std::expected<std::vector<PipeWireDevice>, BackendError> list_pipewire_devices() {
    return not_here();
}

std::expected<std::unique_ptr<PipeWireDeviceSource>, BackendError>
PipeWireDeviceSource::create(const PipeWireSourceConfig& /*config*/) {
    return not_here();
}

// create() never makes one, so nothing below is ever called.

PipeWireDeviceSource::PipeWireDeviceSource(Key /*key*/, PipeWireSourceConfig config,
                                           std::unique_ptr<Connection> connection,
                                           PipeWireDevice device)
    : config_{std::move(config)}, connection_{std::move(connection)}, device_{std::move(device)} {}

PipeWireDeviceSource::~PipeWireDeviceSource() = default;

bool PipeWireDeviceSource::available() {
    return false;
}

std::expected<std::unique_ptr<AudioBackend>, BackendError>
PipeWireDeviceSource::open(RenderCore& /*core*/, DriverId /*driver*/) {
    return not_here();
}

const PipeWireDevice& PipeWireDeviceSource::device() const noexcept {
    return device_;
}

} // namespace ks::engine
