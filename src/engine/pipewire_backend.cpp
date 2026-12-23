// SPDX-License-Identifier: GPL-3.0-or-later
// Stubs: the acceptance tests compile against them, and fail, until the
// backend is written (specs/pipewire-backend/spec.md).
#include <ks/engine/pipewire_backend.h>

#include "pipewire_library.h"

#include <expected>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace ks::engine {
namespace {

std::unexpected<BackendError> not_written() {
    return std::unexpected{BackendError{.kind = BackendError::Kind::NoBackend,
                                        .message = "the PipeWire backend isn't written yet"}};
}

} // namespace

std::expected<std::string, BackendError> check_pipewire_library(const std::string& /*path*/) {
    return not_written();
}

std::expected<std::vector<PipeWireDevice>, BackendError> list_pipewire_devices() {
    return not_written();
}

std::expected<PipeWireFormat, BackendError>
choose_pipewire_format(const PipeWireDevice& /*device*/, const PipeWireSourceConfig& /*config*/) {
    return not_written();
}

class PipeWireDeviceSource::Connection {};

std::expected<std::unique_ptr<PipeWireDeviceSource>, BackendError>
PipeWireDeviceSource::create(const PipeWireSourceConfig& /*config*/) {
    return not_written();
}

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
    return not_written();
}

const PipeWireDevice& PipeWireDeviceSource::device() const noexcept {
    return device_;
}

} // namespace ks::engine
