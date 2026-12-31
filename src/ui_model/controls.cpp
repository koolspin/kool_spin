// SPDX-License-Identifier: GPL-3.0-or-later

#include <ks/ui_model/controls.h>

#include <ks/client/snapshot.h>
#include <ks/ipc/state.h>
#include <ks/ui_model/session_line.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace ks::ui_model {

namespace {

/// What a click of the wheel changes: a rate, dB, and a part of the travel.
constexpr double kTempoClick = 0.001;
constexpr double kTrimClick = 0.5;
constexpr double kOtherClick = 0.02;

/// `position` within the travel, and 0 for NaN.
double on_travel(double position) noexcept {
    return position >= 0.0 ? std::min(position, 1.0) : 0.0;
}

/// The part of the travel that a click of the wheel moves `slider` by.
double click_travel(Slider slider) noexcept {
    switch (slider) {
    case Slider::Tempo:
        return kTempoClick / (2.0 * kTempoRange);
    case Slider::Trim:
        return kTrimClick / (2.0 * kTrimRange);
    case Slider::Fader:
    case Slider::MainLevel:
    case Slider::HeadphoneLevel:
    case Slider::CueMix:
    case Slider::Crossfader:
        break;
    }
    return kOtherClick;
}

/// The value at the centre of `slider`, if it goes back there.
std::optional<double> centre(Slider slider) noexcept {
    switch (slider) {
    case Slider::Tempo:
        return 1.0;
    case Slider::Trim:
        return 0.0;
    case Slider::Crossfader:
        return 0.5;
    case Slider::Fader:
    case Slider::MainLevel:
    case Slider::HeadphoneLevel:
    case Slider::CueMix:
        break;
    }
    return std::nullopt;
}

/// A key: what's on it, and what it does.
struct Key {
    char32_t character;
    KeyAction action;
    std::uint32_t deck;
};

/// The table of requirement 26.
constexpr std::array kKeys{
    Key{.character = U'A', .action = KeyAction::Cue, .deck = 0},
    Key{.character = U'S', .action = KeyAction::Play, .deck = 0},
    Key{.character = U'D', .action = KeyAction::Phones, .deck = 0},
    Key{.character = U'Q', .action = KeyAction::Slower, .deck = 0},
    Key{.character = U'W', .action = KeyAction::Faster, .deck = 0},

    Key{.character = U'K', .action = KeyAction::Cue, .deck = 1},
    Key{.character = U'L', .action = KeyAction::Play, .deck = 1},
    Key{.character = U'J', .action = KeyAction::Phones, .deck = 1},
    Key{.character = U'O', .action = KeyAction::Slower, .deck = 1},
    Key{.character = U'P', .action = KeyAction::Faster, .deck = 1},

    Key{.character = U'Z', .action = KeyAction::Cue, .deck = 2},
    Key{.character = U'X', .action = KeyAction::Play, .deck = 2},
    Key{.character = U'C', .action = KeyAction::Phones, .deck = 2},
    Key{.character = U'E', .action = KeyAction::Slower, .deck = 2},
    Key{.character = U'R', .action = KeyAction::Faster, .deck = 2},

    Key{.character = U',', .action = KeyAction::Cue, .deck = 3},
    Key{.character = U'.', .action = KeyAction::Play, .deck = 3},
    Key{.character = U'M', .action = KeyAction::Phones, .deck = 3},
    Key{.character = U'U', .action = KeyAction::Slower, .deck = 3},
    Key{.character = U'I', .action = KeyAction::Faster, .deck = 3},

    Key{.character = U'V', .action = KeyAction::CrossfaderToA, .deck = 0},
    Key{.character = U'N', .action = KeyAction::CrossfaderToB, .deck = 0},
    Key{.character = U'B', .action = KeyAction::CrossfaderCentre, .deck = 0},
    Key{.character = U'+', .action = KeyAction::ZoomIn, .deck = 0},
    Key{.character = U'-', .action = KeyAction::ZoomOut, .deck = 0},
};

bool is_nudge(KeyAction action) noexcept {
    return action == KeyAction::Slower || action == KeyAction::Faster;
}

/// The rest are the crossfader's and the zoom's.
bool is_for_a_deck(KeyAction action) noexcept {
    return action == KeyAction::Cue || action == KeyAction::Play || action == KeyAction::Phones ||
           is_nudge(action);
}

} // namespace

double slider_position(Slider slider, double value) noexcept {
    switch (slider) {
    case Slider::Tempo:
        return on_travel((((value - 1.0) / kTempoRange) + 1.0) / 2.0);
    case Slider::Trim:
        return on_travel(((value / kTrimRange) + 1.0) / 2.0);
    case Slider::MainLevel:
    case Slider::HeadphoneLevel:
        return on_travel(std::pow(10.0, value / 40.0));
    case Slider::Fader:
    case Slider::CueMix:
    case Slider::Crossfader:
        break;
    }
    return on_travel(value);
}

double slider_value(Slider slider, double position) noexcept {
    const double at = on_travel(position);
    switch (slider) {
    case Slider::Tempo:
        return 1.0 + (kTempoRange * ((2.0 * at) - 1.0));
    case Slider::Trim:
        return kTrimRange * ((2.0 * at) - 1.0);
    case Slider::MainLevel:
    case Slider::HeadphoneLevel:
        // The gain is the position squared.
        return at > 0.0 ? 40.0 * std::log10(at) : -std::numeric_limits<double>::infinity();
    case Slider::Fader:
    case Slider::CueMix:
    case Slider::Crossfader:
        break;
    }
    return at;
}

std::string level_text(double db) {
    if (std::isnan(db) || db == std::numeric_limits<double>::infinity()) {
        return "? dB";
    }
    if (std::isinf(db)) {
        return "-\u221E dB";
    }
    // Rounded first, so that a level just below 0 isn't -0.0 dB.
    const double tenths = std::round(db * 10.0);
    return tenths == 0.0 ? "0.0 dB" : std::format("{:+.1f} dB", tenths / 10.0);
}

SliderControl::SliderControl(Slider slider) noexcept : slider_{slider} {}

void SliderControl::update(double value, std::uint64_t read, Clock::time_point now) noexcept {
    engine_ = value;
    unread_.update(read, now);
}

void SliderControl::grab() noexcept {
    wanted_ = value();
    held_ = true;
}

void SliderControl::drag(double travel, bool fine) noexcept {
    if (held_) {
        move(fine ? travel * kFine : travel);
    }
}

void SliderControl::let_go() noexcept {
    held_ = false;
}

bool SliderControl::held() const noexcept {
    return held_;
}

void SliderControl::wheel(double clicks, bool fine) noexcept {
    const double travel = clicks * click_travel(slider_);
    move(fine ? travel * kFine : travel);
}

void SliderControl::move(double travel) noexcept {
    // From the end, for a value beyond it.
    const double from = position();
    const double to = on_travel(from + travel);
    // Pushed against its end, it keeps even a value beyond it.
    if (!std::isnan(travel) && to != from) {
        move_to(slider_value(slider_, to));
    }
}

void SliderControl::reset() noexcept {
    if (const std::optional<double> middle = centre(slider_)) {
        move_to(*middle);
    }
}

void SliderControl::move_to(double value) noexcept {
    if (value != this->value()) {
        wanted_ = value;
        unsent_ = true;
    }
}

std::optional<double> SliderControl::to_send() const noexcept {
    return unsent_ ? std::optional{wanted_} : std::nullopt;
}

void SliderControl::sent(std::uint64_t sequence, Clock::time_point now) noexcept {
    if (unsent_) {
        unread_.sent(wanted_, sequence, now);
        unsent_ = false;
    }
}

void SliderControl::lose() noexcept {
    held_ = false;
    unsent_ = false;
    unread_.forget();
}

double SliderControl::value() const noexcept {
    return held_ || unsent_ ? wanted_ : unread_.value().value_or(engine_);
}

double SliderControl::position() const noexcept {
    return slider_position(slider_, value());
}

std::optional<KeyPress> Keys::press(char32_t character, std::uint32_t place, bool shift,
                                    bool repeat, int shown) {
    const std::span<const Key> keys{kKeys};
    const auto key = std::ranges::find(keys, character, &Key::character);
    if (key == keys.end()) {
        return std::nullopt;
    }
    if (is_for_a_deck(key->action) && (repeat || !std::cmp_less(key->deck, shown))) {
        return std::nullopt;
    }
    const KeyPress pressed{
        .action = key->action, .deck = key->deck, .fast = shift && is_nudge(key->action)};
    if (is_nudge(key->action) || key->action == KeyAction::Cue) {
        held_.insert_or_assign(place, pressed);
    }
    return pressed;
}

std::optional<KeyPress> Keys::release(std::uint32_t place) {
    const auto held = held_.find(place);
    if (held == held_.end()) {
        return std::nullopt;
    }
    const KeyPress released = held->second;
    held_.erase(held);
    return released;
}

std::vector<KeyPress> Keys::release_all() {
    std::vector<KeyPress> released;
    released.reserve(held_.size());
    for (const auto& [place, pressed] : held_) {
        released.push_back(pressed);
    }
    held_.clear();
    return released;
}

void DecksShown::update(const std::array<client::DeckInfo, ipc::kStateDecks>& decks) noexcept {
    must_show_four_ = false;
    bool new_track = false;
    const std::span before_now{tracks_};
    const auto extra = std::span{decks}.last(before_now.size());
    for (std::size_t i = 0; i < extra.size(); ++i) {
        const client::DeckInfo& deck = extra[i];
        std::optional<std::uint64_t>& before = before_now[i];
        const std::optional<std::uint64_t> track =
            deck.loaded ? std::optional{deck.track_id} : std::nullopt;
        new_track = new_track || (track && track != before);
        before = track;
        must_show_four_ = must_show_four_ || deck.playing;
    }
    if (new_track || must_show_four_) {
        count_ = 4;
    }
}

void DecksShown::show(int count) noexcept {
    if (count == 4 || (count == 2 && can_show_two())) {
        count_ = count;
    }
}

} // namespace ks::ui_model
