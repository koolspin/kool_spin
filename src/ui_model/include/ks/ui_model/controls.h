// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// The sliders, the switches, the keys, and how many decks are shown
/// (specs/deck-views/spec.md requirements 3, 16, 19, 20, 22 to 24, 26, and 27).

#include <ks/client/snapshot.h>
#include <ks/ipc/state.h>
#include <ks/ui_model/session_line.h>
#include <ks/ui_model/unread.h>

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace ks::ui_model {

// ---- Sliders -----------------------------------------------------------------------

enum class Slider : std::uint8_t {
    Tempo,          ///< A rate, within kTempoRange of 1.
    Trim,           ///< dB, within kTrimRange of 0.
    Fader,          ///< 0 to 1.
    MainLevel,      ///< dB, whose gain is the position squared.
    HeadphoneLevel, ///< The same.
    CueMix,         ///< 0 to 1.
    Crossfader,     ///< 0 to 1.
};

inline constexpr double kTempoRange = 0.08;
inline constexpr double kTrimRange = 12.0;
/// How much of a movement counts with Shift.
inline constexpr double kFine = 0.1;
/// How far a key moves the crossfader.
inline constexpr double kKeyStep = 0.05;

/// Where `slider` stands for `value`: 0 to 1, from left to right or from bottom
/// to top. At its end for a value beyond it, and at 0 for NaN.
[[nodiscard]] double slider_position(Slider slider, double value) noexcept;
/// The value of `slider` at `position`, which is clamped to 0 to 1.
[[nodiscard]] double slider_value(Slider slider, double position) noexcept;

/// dB with one decimal and a sign, but for 0: `+3.0 dB`, `0.0 dB`, `-8.9 dB`;
/// `-∞ dB` for −∞, and `? dB` for NaN and +∞.
[[nodiscard]] std::string level_text(double db);

/// One slider: what it shows, and what it sends. Movements are in parts of its
/// travel, positive to the right and up.
class SliderControl {
public:
    explicit SliderControl(Slider slider) noexcept;

    /// The engine's value, and the last sequence number that it has read from
    /// our ring, at `now`. Once per frame.
    void update(double value, std::uint64_t read, Clock::time_point now) noexcept;

    /// The hand takes it, which changes nothing; moves it by `travel` since the
    /// last time; and lets it go.
    void grab() noexcept;
    void drag(double travel, bool fine) noexcept;
    void let_go() noexcept;
    [[nodiscard]] bool held() const noexcept;

    /// The wheel turns by `clicks`.
    void wheel(double clicks, bool fine) noexcept;
    /// A key moves it by `travel`.
    void move(double travel) noexcept;
    /// To its centre, if it has one: the tempo, the trim, and the crossfader.
    void reset() noexcept;

    /// The value to send with this frame, if it has moved since the last one
    /// that was sent. The same again until sent() is called.
    [[nodiscard]] std::optional<double> to_send() const noexcept;
    void sent(std::uint64_t sequence, Clock::time_point now) noexcept;
    /// There's no ring any more: it shows the engine's value, and sends nothing.
    void lose() noexcept;

    /// What it shows: the hand's value, or the last one sent until the engine
    /// has read it or kUnreadFor has passed, or else the engine's.
    [[nodiscard]] double value() const noexcept;
    [[nodiscard]] double position() const noexcept;

private:
    void move_to(double value) noexcept;

    Slider slider_;
    bool held_ = false;
    /// Whether wanted_ is still to be sent. It then waits for as long as it takes.
    bool unsent_ = false;
    double engine_ = 0.0;
    /// The hand's value, which counts while held_ or unsent_.
    double wanted_ = 0.0;
    Unread<double> unread_;
};

// ---- Switches ----------------------------------------------------------------------

/// PHONES (a bool), or the crossfader's side (a client::Side): what it shows,
/// and so what the next press starts from.
template <typename Value>
class Switch {
public:
    /// The engine's value, and the last sequence number that it has read from
    /// our ring, at `now`. Once per frame.
    void update(Value value, std::uint64_t read, Clock::time_point now) noexcept {
        engine_ = value;
        unread_.update(read, now);
    }

    /// `value` was sent, with this number.
    void sent(Value value, std::uint64_t sequence, Clock::time_point now) noexcept {
        unread_.sent(value, sequence, now);
    }

    /// There's no ring any more: it shows the engine's value.
    void lose() noexcept { unread_.forget(); }

    /// The last value sent until the engine has read it or kUnreadFor has
    /// passed, or else the engine's.
    [[nodiscard]] Value value() const noexcept { return unread_.value().value_or(engine_); }

private:
    Value engine_{};
    Unread<Value> unread_;
};

// ---- The keyboard ------------------------------------------------------------------

enum class KeyAction : std::uint8_t {
    Cue,
    Play,
    Phones,
    Slower,
    Faster,
    CrossfaderToA,
    CrossfaderToB,
    CrossfaderCentre,
    ZoomIn,
    ZoomOut,
};

/// What a key does.
struct KeyPress {
    KeyAction action = KeyAction::Cue;
    /// From 0; 0 for what isn't a deck's.
    std::uint32_t deck = 0;
    /// A nudge with Shift.
    bool fast = false;

    friend bool operator==(const KeyPress&, const KeyPress&) = default;
};

/// Which keys do what, and which are down.
class Keys {
public:
    /// A key goes down. `character` is what's on it, a letter in upper case;
    /// `place` tells it from every other key, whatever Shift does to its
    /// character. `repeat` is true for the keyboard's own repeats, which count
    /// only for the crossfader and the zoom. Nothing for a key that isn't ours,
    /// or for a deck that isn't among the first `shown`.
    [[nodiscard]] std::optional<KeyPress> press(char32_t character, std::uint32_t place, bool shift,
                                                bool repeat, int shown);
    /// The key at `place` goes up: what's let go, if it held something, which is
    /// only CUE or a nudge.
    [[nodiscard]] std::optional<KeyPress> release(std::uint32_t place);
    /// All of them go up.
    [[nodiscard]] std::vector<KeyPress> release_all();

private:
    /// What each key that's down holds, by its place: CUE and the nudges only.
    std::map<std::uint32_t, KeyPress> held_;
};

// ---- 2 or 4 decks ------------------------------------------------------------------

class DecksShown {
public:
    /// The decks' state. Once per frame. Shows 4 when deck 3 or 4 gets a track,
    /// or another one, or starts to play.
    void update(const std::array<client::DeckInfo, ipc::kStateDecks>& decks) noexcept;
    /// Shows `count`, 2 or 4, unless it can't.
    void show(int count) noexcept;
    [[nodiscard]] int count() const noexcept { return count_; }
    /// False while deck 3 or 4 plays.
    [[nodiscard]] bool can_show_two() const noexcept { return !must_show_four_; }

private:
    int count_ = 2;
    /// Whether deck 3 or 4 plays.
    bool must_show_four_ = false;
    /// The tracks on decks 3 and 4, as of the last update().
    std::array<std::optional<std::uint64_t>, ipc::kStateDecks - 2> tracks_;
};

} // namespace ks::ui_model
