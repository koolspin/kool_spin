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
    /// The hand has put the deck at this track frame. A CUE that's held stays so.
    [[nodiscard]] Commands seek_to(double frame);
    /// Everything that's held is let go.
    [[nodiscard]] Commands release_all();

    /// The deck as the engine published it last, but playing, at the position,
    /// and with the cue point that it was sent, until the engine has read that.
    [[nodiscard]] client::DeckInfo state() const noexcept;
    /// `published`, the deck as the engine published it, for its row in the
    /// waveforms: with the cue point that it was sent, and while it's paused, at
    /// the position too. A deck that plays is drawn where it's heard, whatever it
    /// was sent.
    [[nodiscard]] client::DeckInfo in_row(client::DeckInfo published) const noexcept;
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
    /// A CUE that's held.
    struct Hold {
        /// The track that it began on. Another one ends it.
        std::uint64_t track_id = 0;
        /// The deck plays only because of it, and goes back when it's let go.
        bool preview = false;
    };
    /// What the commands returned last ask for. It counts from sent() on: if
    /// they couldn't be sent, it never does.
    struct Asked {
        /// The CUE that's held from then on.
        std::optional<Hold> hold;
        /// PLAY: a CUE that's held doesn't count any more.
        bool ends_hold = false;
        std::optional<bool> playing;
        /// In track frames, like the cue point.
        std::optional<double> position;
        std::optional<double> cue;
        /// The nudge that's held from then on, or its new tempo.
        std::optional<Bend> bend;
        /// The tempo, without a nudge.
        std::optional<double> tempo;
    };

    /// Whatever the state says: a deck keeps its rate without a track.
    [[nodiscard]] Commands end_nudge();
    /// Whatever the state says, which may not show the start yet.
    [[nodiscard]] Commands end_cue();
    /// Pauses, and then seeks to the cue point. In the other order, the deck
    /// could play on from there for a block.
    [[nodiscard]] Commands go_back();

    /// The state, with what the engine hasn't read yet laid over it.
    [[nodiscard]] bool playing() const noexcept;
    [[nodiscard]] double position() const noexcept;
    [[nodiscard]] double cue() const noexcept;
    [[nodiscard]] bool at_cue() const noexcept;
    /// The deck plays only for as long as CUE is held.
    [[nodiscard]] bool previewing() const noexcept;

    std::uint32_t deck_;
    /// As the engine published it last.
    client::DeckInfo state_;
    std::optional<Hold> hold_;
    std::optional<Bend> bend_;
    Asked asked_;
    // Each until its own command has been read.
    Unread<bool> playing_;
    Unread<double> position_;
    Unread<double> cue_;
    /// The tempo sent while no nudge was held.
    Unread<double> tempo_;
};

} // namespace ks::ui_model
