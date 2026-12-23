// SPDX-License-Identifier: GPL-3.0-or-later
#include <ks/engine/system_backend.h>

#include <expected>
#include <string>

namespace ks::engine {
namespace {

std::unexpected<BackendError> not_implemented() {
    return std::unexpected{
        BackendError{.kind = BackendError::Kind::StartFailed, .message = "not implemented"}};
}

} // namespace

std::string fallback_warning(const SystemChoice& /*choice*/) {
    return "not implemented";
}

std::expected<SystemDeviceList, BackendError> list_system_devices(MiniaudioBackends /*fallback*/) {
    return not_implemented();
}

std::expected<SystemSource, BackendError>
create_system_source(const SystemSourceConfig& /*config*/) {
    return not_implemented();
}

} // namespace ks::engine
