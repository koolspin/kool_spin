// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// A block's output latency, by PipeWire's account
/// (specs/pipewire-backend/spec.md requirement 11). Internal to ks::engine,
/// with no PipeWire types, so that it's tested everywhere.

#include <ks/core/realtime.h>

#include <chrono>
#include <cstdint>

namespace ks::engine {

/// What PipeWire reports about a stream's timing.
struct PipeWireTiming {
    /// When it was true: the time of PipeWire's last cycle, on the monotonic
    /// clock, in nanoseconds. 0: PipeWire doesn't say.
    std::int64_t cycle_time = 0;
    /// The delay from the stream to the device, in units of
    /// `unit_numerator` / `unit_denominator` seconds.
    std::int64_t delay = 0;
    std::uint32_t unit_numerator = 0;
    /// 0: PipeWire doesn't say.
    std::uint32_t unit_denominator = 0;
    /// The frames already in the stream, at `sample_rate`: those in buffers
    /// PipeWire hasn't taken yet, and those in its converter.
    std::uint64_t queued = 0;
    std::uint64_t buffered = 0;
    std::uint32_t sample_rate = 0;
};

/// How long after `host_time` the next frame given to the stream leaves the
/// device: from 0 to 1 s, and 0 if PipeWire doesn't say.
[[nodiscard]] std::chrono::nanoseconds
pipewire_output_latency(const PipeWireTiming& timing,
                        std::chrono::steady_clock::time_point host_time) noexcept KS_NONBLOCKING;

} // namespace ks::engine
