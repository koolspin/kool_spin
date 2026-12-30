// SPDX-License-Identifier: GPL-3.0-or-later
// macOS only: the questions that core_audio_latency.h asks Core Audio.
#include "core_audio_latency.h"
#include <CoreAudio/CoreAudio.h>

#include <array>
#include <cstdint>
#include <optional>

namespace ks::engine {

namespace {

/// A property of `object` that is one 32-bit number.
std::optional<std::uint32_t> number(AudioObjectID object, AudioObjectPropertySelector property,
                                    AudioObjectPropertyScope scope) noexcept {
    const AudioObjectPropertyAddress address{
        .mSelector = property,
        .mScope = scope,
        .mElement = kAudioObjectPropertyElementMain,
    };
    UInt32 value = 0;
    UInt32 size = sizeof(value);
    if (AudioObjectGetPropertyData(object, &address, 0, nullptr, &size, &value) != noErr ||
        size != sizeof(value)) {
        return std::nullopt;
    }
    return value;
}

/// The first of `device`'s output streams.
std::optional<AudioObjectID> first_output_stream(AudioObjectID device) noexcept {
    const AudioObjectPropertyAddress address{
        .mSelector = kAudioDevicePropertyStreams,
        .mScope = kAudioObjectPropertyScopeOutput,
        .mElement = kAudioObjectPropertyElementMain,
    };
    // Core Audio fills in as many streams as fit.
    std::array<AudioObjectID, 1> streams{kAudioObjectUnknown};
    UInt32 size = sizeof(streams);
    if (AudioObjectGetPropertyData(device, &address, 0, nullptr, &size, streams.data()) != noErr ||
        size != sizeof(streams) || streams.front() == kAudioObjectUnknown) {
        return std::nullopt;
    }
    return streams.front();
}

} // namespace

std::optional<CoreAudioDelay> read_core_audio_delay(std::uint32_t device) noexcept {
    const std::optional<AudioObjectID> stream = first_output_stream(device);
    if (!stream.has_value()) {
        return std::nullopt;
    }
    const std::optional<std::uint32_t> latency =
        number(device, kAudioDevicePropertyLatency, kAudioObjectPropertyScopeOutput);
    const std::optional<std::uint32_t> safety_offset =
        number(device, kAudioDevicePropertySafetyOffset, kAudioObjectPropertyScopeOutput);
    const std::optional<std::uint32_t> stream_latency =
        number(*stream, kAudioStreamPropertyLatency, kAudioObjectPropertyScopeGlobal);
    if (!latency.has_value() || !safety_offset.has_value() || !stream_latency.has_value()) {
        return std::nullopt;
    }
    return CoreAudioDelay{
        .device = *latency, .safety_offset = *safety_offset, .stream = *stream_latency};
}

std::optional<std::uint32_t> default_core_audio_output() noexcept {
    const std::optional<std::uint32_t> device =
        number(kAudioObjectSystemObject, kAudioHardwarePropertyDefaultOutputDevice,
               kAudioObjectPropertyScopeGlobal);
    if (device == std::optional<std::uint32_t>{kAudioObjectUnknown}) {
        return std::nullopt;
    }
    return device;
}

} // namespace ks::engine
