// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// Rendering through a PipeWire stream (specs/pipewire-backend/spec.md
/// requirements 9 to 15). Linux only, and internal to ks::engine.

#include <ks/engine/audio_backend.h>
#include <ks/engine/pipewire_backend.h>
#include <ks/engine/render_core.h>

#include "pipewire_connection.h"

#include <expected>
#include <memory>

namespace ks::engine {

/// Opens a stream to `sink` in `format`, not started, to render through
/// `core` as `driver`. Everything its callback uses is allocated here.
/// OpenFailed if PipeWire refuses it.
[[nodiscard]] std::expected<std::unique_ptr<AudioBackend>, BackendError>
open_pipewire_stream(std::shared_ptr<PipeWireConnection> connection, const PipeWireSink& sink,
                     const PipeWireFormat& format, RenderCore& core, DriverId driver);

} // namespace ks::engine
