// SPDX-License-Identifier: GPL-3.0-or-later

#include <ks/ui_model/decks.h>

#include <ks/client/snapshot.h>
#include <ks/ipc/messages.h>
#include <ks/ipc/track_segment.h>
#include <ks/ui_model/text.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ks::ui_model {

namespace {

std::string_view state_name(const client::DeckInfo& deck) {
    if (!deck.playing) {
        return "paused";
    }
    return deck.waiting ? "waiting" : "playing";
}

/// `frames` of the deck's track, in seconds: infinite, which no text shows,
/// without a sample rate.
double seconds(const client::DeckInfo& deck, double frames) {
    return frames / static_cast<double>(deck.track_sample_rate);
}

} // namespace

void TrackFiles::update(const ipc::msg::DeckFiles& files) {
    const auto on_deck = [&files](std::uint64_t id) {
        return std::ranges::any_of(
            files.decks, [id](const ipc::msg::DeckFile& file) { return file.track_id == id; });
    };
    for (const ipc::msg::DeckFile& file : files.decks) {
        if (file.track_id != 0) {
            paths_.insert_or_assign(file.track_id, file.path);
        }
    }
    // The oldest go first, unless they're on a deck.
    for (auto track = paths_.begin(); paths_.size() > kMaxTracks && track != paths_.end();) {
        track = on_deck(track->first) ? std::next(track) : paths_.erase(track);
    }
}

void TrackFiles::clear() noexcept {
    paths_.clear();
}

std::optional<std::string> TrackFiles::path(std::uint64_t track_id) const {
    const auto found = paths_.find(track_id);
    return found == paths_.end() ? std::nullopt : std::optional{found->second};
}

DeckText deck_text(const client::DeckInfo& deck, const TrackFiles& files) {
    if (!deck.loaded) {
        return DeckText{.name = "empty",
                        .state = {},
                        .position = {},
                        .length = {},
                        .rate = {},
                        .loaded = false,
                        .playing = false};
    }
    std::string name = std::format("track {}", deck.track_id);
    if (const std::optional<std::string> path = files.path(deck.track_id)) {
        // The path starts with '/', and is text, not a std::filesystem::path.
        name = path->substr(path->rfind('/') + 1);
    }
    const std::uint64_t frames = deck.complete ? deck.frames_ready : deck.track_frames;
    const bool known = deck.complete || deck.track_frames < ipc::kMaxTrackFrames;
    return DeckText{.name = std::move(name),
                    .state = std::string{state_name(deck)},
                    .position = time_text(seconds(deck, deck.position)),
                    .length = known ? time_text(seconds(deck, static_cast<double>(frames)))
                                    : std::string{kNoTime},
                    .rate = rate_text(deck.rate),
                    .loaded = true,
                    .playing = deck.playing};
}

std::vector<std::string> showing_lines(const client::Snapshot& snapshot, const TrackFiles& files) {
    std::vector<std::string> lines;
    std::size_t number = 0;
    for (const client::DeckInfo& deck : snapshot.decks) {
        ++number;
        if (deck.loaded) {
            lines.push_back(std::format(
                "showing deck {}: {} {} at {:.1f} s", number, state_name(deck),
                files.path(deck.track_id).value_or(std::format("track {}", deck.track_id)),
                seconds(deck, deck.position)));
        }
    }
    if (lines.empty()) {
        lines.emplace_back("showing no loaded deck");
    }
    return lines;
}

} // namespace ks::ui_model
