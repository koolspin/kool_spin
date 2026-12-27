// SPDX-License-Identifier: GPL-3.0-or-later

#include <ks/ui_model/waveform.h>

#include <ks/analysis/results.h>
#include <ks/client/snapshot.h>

#include <cstdint>
#include <optional>
#include <span>
#include <string>

namespace ks::ui_model {

// Stubs, until step 4 is built.

TrackWaveform make_waveform(const analysis::Analysis& /*analysis*/, std::uint32_t /*sample_rate*/) {
    return {};
}

bool fits(const TrackWaveform& /*waveform*/, const client::DeckInfo& /*deck*/) noexcept {
    return false;
}

int Zoom::span() const noexcept {
    return std::span{kSpans}[index_];
}

void Zoom::in() noexcept {}

void Zoom::out() noexcept {}

RowView row_view(const client::DeckInfo& /*deck*/, std::optional<double> /*position*/,
                 const TrackWaveform* /*waveform*/, int /*span*/, double /*width*/) noexcept {
    return {};
}

std::string tempo_text(const TrackWaveform* /*waveform*/, double /*rate*/) {
    return {};
}

} // namespace ks::ui_model
