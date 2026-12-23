// SPDX-License-Identifier: GPL-3.0-or-later
#include "pipewire_latency.h"

#include <algorithm>
#include <chrono>
#include <cstdint>

namespace ks::engine {

std::chrono::nanoseconds
pipewire_output_latency(const PipeWireTiming& timing,
                        std::chrono::steady_clock::time_point host_time) noexcept KS_NONBLOCKING {
    if (timing.cycle_time <= 0 || timing.unit_numerator == 0 || timing.unit_denominator == 0 ||
        timing.sample_rate == 0) {
        return std::chrono::nanoseconds{0};
    }
    // In double, no value PipeWire could give overflows, and a time since the
    // machine started is exact to better than a microsecond for centuries.
    constexpr double kSecond = 1e9;
    const auto host =
        static_cast<double>(std::chrono::nanoseconds{host_time.time_since_epoch()}.count());
    const double since_cycle = host - static_cast<double>(timing.cycle_time);
    const double delay = static_cast<double>(timing.delay) * kSecond *
                         static_cast<double>(timing.unit_numerator) /
                         static_cast<double>(timing.unit_denominator);
    const double waiting =
        (static_cast<double>(timing.queued) + static_cast<double>(timing.buffered)) * kSecond /
        static_cast<double>(timing.sample_rate);
    const double latency = std::clamp(delay + waiting - since_cycle, 0.0, kSecond);
    return std::chrono::nanoseconds{static_cast<std::int64_t>(latency)};
}

} // namespace ks::engine
