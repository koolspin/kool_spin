// SPDX-License-Identifier: GPL-3.0-or-later
// Choosing a sink's format, which needs no PipeWire
// (specs/pipewire-backend/spec.md requirement 7).
#include <ks/engine/block.h>
#include <ks/engine/pipewire_backend.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <format>
#include <string>
#include <utility>

namespace ks::engine {
namespace {

/// The rates to play at if the sink supports them, best first: most music's
/// own, then the commonest other.
constexpr std::array<std::uint32_t, 2> kPreferredRates{44'100, 48'000};

bool supports(const PipeWireRates& rates, std::uint32_t rate) {
    if (!rates.listed.empty()) {
        return std::ranges::contains(rates.listed, rate);
    }
    return rate >= rates.lowest && rate <= rates.highest;
}

std::unexpected<BackendError> failure(BackendError::Kind kind, std::string message) {
    return std::unexpected{BackendError{.kind = kind, .message = std::move(message)}};
}

} // namespace

std::expected<PipeWireFormat, BackendError>
choose_pipewire_format(const PipeWireDevice& device, const PipeWireSourceConfig& config) {
    const std::size_t channels =
        config.channels != 0 ? std::size_t{config.channels} : device.positions.size();
    if (channels == 0 || channels > device.positions.size()) {
        return failure(BackendError::Kind::OpenFailed,
                       std::format("{} has {} channels, and {} were asked for", device.description,
                                   device.positions.size(), channels));
    }
    if (channels > kMaxOutputChannels) {
        return failure(BackendError::Kind::TooManyChannels,
                       std::format("{} channels: the engine renders at most {}", channels,
                                   kMaxOutputChannels));
    }

    std::uint32_t rate = config.sample_rate;
    if (rate == 0) {
        const auto* const preferred = std::ranges::find_if(
            kPreferredRates, [&](std::uint32_t each) { return supports(device.rates, each); });
        rate = preferred != kPreferredRates.end() ? *preferred : device.rates.default_rate;
    }
    return PipeWireFormat{
        .sample_rate = rate,
        .channels = static_cast<std::uint32_t>(channels),
        .period_frames = config.period_frames != 0 ? config.period_frames : kPipeWirePeriodFrames,
    };
}

} // namespace ks::engine
