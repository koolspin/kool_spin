// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// Loading libpipewire at run time (specs/pipewire-backend/spec.md
/// requirement 2). Internal to ks::engine, and declared here for its tests.

#include <ks/engine/audio_backend.h>

#include <expected>
#include <string>
#include <string_view>

namespace ks::engine {

/// The library the backend loads.
inline constexpr const char* kPipeWireLibrary = "libpipewire-0.3.so.0";

/// Loads the library at `path`, as dlopen() finds it, and checks that it's
/// 1.0 or later and has every function we need. Returns its version, or
/// NoBackend with a message that names the library that's missing, the
/// version that's too old, or the function it lacks. The version is checked
/// before the other functions.
[[nodiscard]] std::expected<std::string, BackendError>
check_pipewire_library(const std::string& path);

/// The configuration for clients that loads PipeWire's real-time module, in
/// PipeWire `version`, such as "1.0.5": client-rt.conf, which 1.4 merged into
/// client.conf (specs/pipewire-default/spec.md requirement 7).
[[nodiscard]] const char* pipewire_client_config(std::string_view version) noexcept;

/// Keeps libdbus in memory if PipeWire's real-time module has loaded it, once
/// a context has been created. The module is unloaded with its context, and
/// libdbus with it, which would leak libdbus's globals at each reconnection.
/// Never loads it.
void keep_dbus_loaded() noexcept;

} // namespace ks::engine
