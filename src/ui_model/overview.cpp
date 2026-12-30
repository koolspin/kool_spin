// SPDX-License-Identifier: GPL-3.0-or-later
// Stubs: specs/deck-views/plan.md has them written.

#include <ks/ui_model/overview.h>

#include <ks/client/snapshot.h>
#include <ks/ipc/analysis_segment.h>
#include <ks/ui_model/waveform.h>

#include <optional>
#include <string>
#include <vector>

namespace ks::ui_model {

std::vector<ipc::WaveformPoint> overview_columns(const TrackWaveform& /*waveform*/, int /*width*/) {
    return {};
}
std::optional<double> overview_x(const client::DeckInfo& /*deck*/, double /*frame*/,
                                 double /*width*/) noexcept {
    return std::nullopt;
}
std::optional<double> overview_frame(const client::DeckInfo& /*deck*/, double /*x*/,
                                     double /*width*/) noexcept {
    return std::nullopt;
}
std::optional<double> dragged_frame(const client::DeckInfo& /*deck*/, double /*from*/,
                                    double /*pixels*/, int /*span*/, double /*width*/) noexcept {
    return std::nullopt;
}
std::optional<double> cue_x(const client::DeckInfo& /*deck*/, std::optional<double> /*position*/,
                            int /*span*/, double /*width*/) noexcept {
    return std::nullopt;
}
std::string time_left_text(const client::DeckInfo& /*deck*/) {
    return {};
}

} // namespace ks::ui_model
