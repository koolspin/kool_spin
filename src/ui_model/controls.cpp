// SPDX-License-Identifier: GPL-3.0-or-later

#include <ks/ui_model/controls.h>

#include <ks/client/snapshot.h>
#include <ks/ipc/state.h>
#include <ks/ui_model/session_line.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <format>
#include <limits>
#include <optional>
#include <string>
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

// NOLINTBEGIN(readability-convert-member-functions-to-static): stubs, which
// specs/deck-views/plan.md has written next.
std::optional<KeyPress> Keys::press(char32_t /*character*/, std::uint32_t /*place*/, bool /*shift*/,
                                    bool /*repeat*/, int /*shown*/) {
    return std::nullopt;
}
std::optional<KeyPress> Keys::release(std::uint32_t /*place*/) {
    return std::nullopt;
}
std::vector<KeyPress> Keys::release_all() {
    return {};
}

void DecksShown::update(const std::array<client::DeckInfo, ipc::kStateDecks>& /*decks*/) noexcept {}
void DecksShown::show(int /*count*/) noexcept {}
bool DecksShown::can_show_two() const noexcept {
    return false;
}
// NOLINTEND(readability-convert-member-functions-to-static)

} // namespace ks::ui_model
