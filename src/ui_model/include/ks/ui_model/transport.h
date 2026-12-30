// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// A deck's CUE, PLAY, tempo, and nudge (specs/deck-views/spec.md requirements
/// 12 to 18 and 22): which commands they send. The engine only stores a cue
/// point; what CUE does with it is decided here.

#include <ks/client/command.h>
#include <ks/client/snapshot.h>
#include <ks/ui_model/session_line.h>
#include <ks/ui_model/unread.h>

#include <cstdint>
#include <optional>
#include <vector>

namespace ks::ui_model {

/// Within this many track frames of its cue point, a deck is at it.
inline constexpr double kAtCue = 1.0;
/// How far a nudge bends the tempo, and with Shift.
inline constexpr double kNudge = 0.02;
inline constexpr double kFastNudge = 0.04;

enum class Nudge : std::uint8_t { Slower, Faster };

/// Commands, in the order in which they must be sent.
using Commands = std::vector<client::Command>;

/// One deck. A press returns the commands to send, and the caller says with
/// sent() what the last of them was. From then until the engine has read it, or
/// for kUnreadFor, what they ask for counts as done.
class Transport {
public:
    explicit Transport(std::uint32_t deck) noexcept;

    /// The deck's state, and the last sequence number that the engine has read
    /// from our ring, at `now`, both from a state that was read whole. Once per
    /// frame. Until the first one, and on an
    /// empty deck, nothing sends anything but a nudge's release.
    void update(const client::DeckInfo& deck, std::uint64_t read, Clock::time_point now);
    /// The last of the commands just returned was sent, with this number.
    void sent(std::uint64_t sequence, Clock::time_point now) noexcept;
    /// There's no ring any more: nothing is held, and nothing is awaited.
    void lose() noexcept;

    [[nodiscard]] Commands press_cue();
    [[nodiscard]] Commands release_cue();
    [[nodiscard]] Commands press_play();
    /// Another nudge that's held gives way to this one.
    [[nodiscard]] Commands press_nudge(Nudge nudge, bool fast);
    /// Nothing, unless it's this nudge that counts.
    [[nodiscard]] Commands release_nudge(Nudge nudge);
    /// The slider asks for this rate, without the nudge.
    [[nodiscard]] Commands set_tempo(double rate);
    /// Everything that's held is let go.
    [[nodiscard]] Commands release_all();

    /// The deck's rate without a nudge: what the slider shows.
    [[nodiscard]] double tempo() const noexcept;
    [[nodiscard]] bool cue_lit() const noexcept;
    [[nodiscard]] bool play_lit() const noexcept;

private:
    /// A nudge that's held, and the tempo that it bends.
    struct Bend {
        Nudge nudge = Nudge::Slower;
        double factor = 1.0;
        double tempo = 1.0;
    };
    /// What the commands returned last ask for. It counts from sent() on: if
    /// they couldn't be sent, it never does.
    struct Asked {
        /// The nudge that's held from then on, or its new tempo.
        std::optional<Bend> bend;
        /// The tempo, without a nudge.
        std::optional<double> tempo;
    };

    /// Whatever the state says: a deck keeps its rate without a track.
    [[nodiscard]] Commands end_nudge();

    std::uint32_t deck_;
    /// As the engine published it last.
    client::DeckInfo state_;
    std::optional<Bend> bend_;
    Asked asked_;
    /// The tempo sent while no nudge was held.
    Unread<double> tempo_;
};

} // namespace ks::ui_model
