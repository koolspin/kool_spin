// SPDX-License-Identifier: GPL-3.0-or-later

#include <ks/ui_model/decks.h>

#include <ks/client/snapshot.h>
#include <ks/ipc/messages.h>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

// Stubs, until specs/ui-process/spec.md is built.

namespace ks::ui_model {

void TrackFiles::update(const ipc::msg::DeckFiles& /*files*/) {
    paths_.clear();
}

void TrackFiles::clear() noexcept {
    paths_.clear();
}

std::optional<std::string> TrackFiles::path(std::uint64_t track_id) const {
    const auto found = paths_.find(track_id);
    return found == paths_.end() ? std::nullopt : std::optional{found->second};
}

DeckText deck_text(const client::DeckInfo& /*deck*/, const TrackFiles& /*files*/) {
    return {};
}

std::vector<std::string> showing_lines(const client::Snapshot& /*snapshot*/,
                                       const TrackFiles& /*files*/) {
    return {};
}

} // namespace ks::ui_model
