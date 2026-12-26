// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// What the window shows for each deck: the engine's state, with the file's
/// name from the supervisor (specs/ui-process/spec.md requirements 19, 23, and
/// 24).

#include <ks/client/snapshot.h>
#include <ks/ipc/messages.h>

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace ks::ui_model {

/// The files of the tracks that the supervisor has said are on a deck. The
/// engine's state and a DeckFiles come by different ways, so either can be
/// first: a track stays known after a newer DeckFiles has replaced it, since
/// the engine may show it a little longer.
class TrackFiles {
public:
    /// How many tracks it remembers: those of the last DeckFiles, and then the
    /// ones with the highest IDs.
    static constexpr std::size_t kMaxTracks = 16;

    void update(const ipc::msg::DeckFiles& files);

    /// Forgets everything: another supervisor numbers its tracks afresh.
    void clear() noexcept;

    /// The path of track `track_id`, if it's known.
    [[nodiscard]] std::optional<std::string> path(std::uint64_t track_id) const;

private:
    std::map<std::uint64_t, std::string> paths_;
};

/// One deck, as text.
struct DeckText {
    /// The file's name, without its folder; `track <id>` while it isn't
    /// known; or `empty`.
    std::string name;
    /// `playing`, `paused`, or, if the deck should play but has reached the
    /// end of what's decoded, `waiting`. Empty for an empty deck, as are the
    /// rest.
    std::string state;
    std::string position;
    std::string length;
    std::string rate;
    /// What Play/Pause goes by.
    bool loaded = false;
    bool playing = false;

    friend bool operator==(const DeckText&, const DeckText&) = default;
};

/// `deck` as text. The length is what has been decoded once decoding has
/// ended, and until then the track's estimated length. A track of
/// ipc::kMaxTrackFrames has no estimate: the supervisor makes room for the
/// longest.
[[nodiscard]] DeckText deck_text(const client::DeckInfo& deck, const TrackFiles& files);

/// The lines that ks-ui logs for its first whole state: for each loaded deck,
/// such as `showing deck 1: playing /music/a.wav at 12.3 s`, or else `showing
/// no loaded deck`.
[[nodiscard]] std::vector<std::string> showing_lines(const client::Snapshot& snapshot,
                                                     const TrackFiles& files);

} // namespace ks::ui_model
