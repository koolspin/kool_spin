// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Helpers for the deck-views acceptance tests that don't need Qt
// (specs/deck-views/spec.md): an engine, as far as the window can tell, that
// reads commands only when the test says so.

#include <ks/client/command.h>
#include <ks/client/snapshot.h>
#include <ks/ipc/command.h>
#include <ks/ui_model/session_line.h>

#include <bit>
#include <chrono>
#include <cstdint>
#include <ostream>

namespace ks::client {

/// For Catch2's messages.
inline std::ostream& operator<<(std::ostream& out, const Command& command) {
    return out << "{type " << static_cast<int>(command.type) << ", target " << command.target
               << ", payload " << command.payload[0] << " ("
               << std::bit_cast<double>(command.payload[0]) << ")}";
}

} // namespace ks::client

namespace ks::deck_views::test {

using client::Command;
using std::chrono::milliseconds;
using ui_model::Clock;

inline constexpr Clock::time_point kStart{std::chrono::hours{1}};
/// A frame at 125 Hz.
inline constexpr milliseconds kFrame{8};

/// Command `command`'s real argument.
inline double real(const Command& command) {
    return std::bit_cast<double>(command.payload[0]);
}

/// A paused deck, with a wholly decoded track of 10 s, at its start.
inline client::DeckInfo loaded_deck(std::uint64_t track_id = 7) {
    client::DeckInfo deck;
    deck.loaded = true;
    deck.complete = true;
    deck.track_id = track_id;
    deck.track_sample_rate = 44'100;
    deck.track_frames = 441'000;
    deck.frames_ready = 441'000;
    deck.rate = 1.0;
    return deck;
}

/// What the engine does to `deck` with a deck's command.
inline void obey(client::DeckInfo& deck, const Command& command) {
    switch (command.type) {
    case ipc::CommandType::SetPlaying:
        deck.playing = command.payload[0] != 0;
        break;
    case ipc::CommandType::Seek:
        deck.position = real(command);
        break;
    case ipc::CommandType::SetCuePoint:
        deck.cue = real(command);
        break;
    case ipc::CommandType::SetRate:
        deck.rate = real(command);
        break;
    default:
        break;
    }
}

} // namespace ks::deck_views::test
