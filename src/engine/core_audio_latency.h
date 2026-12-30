// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// What Core Audio says about an output device's delay
/// (specs/miniaudio-devices/spec.md requirement 7). miniaudio doesn't ask it.
/// Internal to ks::engine; the acceptance tests include it.

#include <chrono>
#include <cstdint>
#include <optional>

namespace ks::engine {

/// An output device's delay beyond its buffer, in frames at its own rate.
struct CoreAudioDelay {
    /// kAudioDevicePropertyLatency.
    std::uint32_t device = 0;
    /// kAudioDevicePropertySafetyOffset: how far ahead of the hardware Core
    /// Audio writes.
    std::uint32_t safety_offset = 0;
    /// kAudioStreamPropertyLatency, of the device's first output stream.
    std::uint32_t stream = 0;
};

/// The time from a callback to its first frame leaving a device with `delay`,
/// which plays `sample_rate` frames a second from a buffer of `buffer_frames`:
/// the buffer, and then the delay. None if it can't be true: a rate of 0, or
/// more than a second.
[[nodiscard]] std::optional<std::chrono::nanoseconds>
core_audio_latency(const CoreAudioDelay& delay, std::uint32_t buffer_frames,
                   std::uint32_t sample_rate) noexcept;

#ifdef __APPLE__
/// Asks Core Audio for the delay of the output device with the AudioObjectID
/// `device`. None if it doesn't answer every question. Not for the audio
/// thread.
[[nodiscard]] std::optional<CoreAudioDelay> read_core_audio_delay(std::uint32_t device) noexcept;

/// The system default output device's AudioObjectID. None if there isn't one.
[[nodiscard]] std::optional<std::uint32_t> default_core_audio_output() noexcept;
#endif

} // namespace ks::engine
