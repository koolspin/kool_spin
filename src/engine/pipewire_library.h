// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// Loading libpipewire at run time (specs/pipewire-backend/spec.md
/// requirement 2). Internal to ks::engine, and declared here for its tests.

#include <ks/engine/audio_backend.h>

#include <expected>
#include <string>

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

} // namespace ks::engine
