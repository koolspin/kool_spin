// SPDX-License-Identifier: GPL-3.0-or-later
#include "core_audio_latency.h"

#include <ks/engine/block.h>

#include <chrono>
#include <cstdint>
#include <optional>

namespace ks::engine {

std::optional<std::chrono::nanoseconds> core_audio_latency(const CoreAudioDelay& delay,
                                                           std::uint32_t buffer_frames,
                                                           std::uint32_t sample_rate) noexcept {
    // Four 32-bit counts can't overflow 64 bits.
    const std::uint64_t frames =
        std::uint64_t{buffer_frames} + delay.device + delay.safety_offset + delay.stream;
    if (sample_rate == 0 || frames > sample_rate) {
        return std::nullopt;
    }
    return frames_to_duration(frames, sample_rate);
}

} // namespace ks::engine
