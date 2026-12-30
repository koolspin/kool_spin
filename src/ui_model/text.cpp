// SPDX-License-Identifier: GPL-3.0-or-later

#include <ks/ui_model/text.h>

#include <ks/client/snapshot.h>
#include <ks/ipc/state.h>

#include "tenths.h"

#include <cmath>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <string_view>

namespace ks::ui_model {

namespace {

/// The first time that isn't shown.
constexpr double kMaxSeconds = 100.0 * 3'600.0;

std::string_view output_name(client::OutputState state) {
    switch (state) {
    case client::OutputState::Stopped:
        return "stopped";
    case client::OutputState::Playing:
        return "playing";
    case client::OutputState::Freewheeling:
        return "no device";
    case client::OutputState::Attaching:
        return "starting";
    }
    return "unknown";
}

} // namespace

std::optional<std::uint64_t> shown_tenths(double seconds) noexcept {
    const bool in_range = seconds >= 0.0 && seconds < kMaxSeconds; // Not NaN.
    if (!in_range) {
        return std::nullopt;
    }
    return static_cast<std::uint64_t>(seconds * 10.0);
}

std::string tenths_text(std::uint64_t tenths) {
    return std::format("{}:{:02}.{}", tenths / 600, tenths / 10 % 60, tenths % 10);
}

std::string time_text(double seconds) {
    const std::optional<std::uint64_t> tenths = shown_tenths(seconds);
    return tenths ? tenths_text(*tenths) : std::string{kNoTime};
}

std::string rate_text(double rate) {
    const bool in_range = rate >= -ipc::kMaxDeckRate && rate <= ipc::kMaxDeckRate; // Not NaN.
    if (!in_range) {
        return "? %";
    }
    // Rounded first, so that a rate just below 1 isn't -0.0 %.
    const double tenths = std::round((rate - 1.0) * 1'000.0);
    return std::format("{:+.1f} %", tenths == 0.0 ? 0.0 : tenths / 10.0);
}

std::string output_text(const client::EngineInfo& engine) {
    if (engine.heartbeat == 0) {
        return {};
    }
    std::string text = std::format("Output: {}", output_name(engine.state));
    if (engine.sample_rate != 0) {
        text += std::format(", {} Hz", engine.sample_rate);
    }
    return text;
}

} // namespace ks::ui_model
