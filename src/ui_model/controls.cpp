// SPDX-License-Identifier: GPL-3.0-or-later
// Stubs: specs/deck-views/plan.md has them written.

#include <ks/ui_model/controls.h>

#include <ks/client/snapshot.h>
#include <ks/ipc/state.h>
#include <ks/ui_model/session_line.h>

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

// NOLINTBEGIN(readability-convert-member-functions-to-static): stubs
namespace ks::ui_model {

double slider_position(Slider /*slider*/, double /*value*/) noexcept {
    return 0.0;
}
double slider_value(Slider /*slider*/, double /*position*/) noexcept {
    return 0.0;
}
std::string level_text(double /*db*/) {
    return {};
}

SliderControl::SliderControl(Slider slider) noexcept : slider_{slider} {}

void SliderControl::update(double value, std::uint64_t /*read*/,
                           Clock::time_point /*now*/) noexcept {
    engine_ = value;
}
void SliderControl::grab() noexcept {}
void SliderControl::drag(double /*travel*/, bool /*fine*/) noexcept {}
void SliderControl::let_go() noexcept {}
bool SliderControl::held() const noexcept {
    return false;
}
void SliderControl::wheel(double /*clicks*/, bool /*fine*/) noexcept {}
void SliderControl::move(double /*travel*/) noexcept {}
void SliderControl::reset() noexcept {}
std::optional<double> SliderControl::to_send() const noexcept {
    return std::nullopt;
}
void SliderControl::sent(std::uint64_t /*sequence*/, Clock::time_point /*now*/) noexcept {}
void SliderControl::lose() noexcept {}
double SliderControl::value() const noexcept {
    return engine_;
}
double SliderControl::position() const noexcept {
    return slider_position(slider_, engine_);
}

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

} // namespace ks::ui_model
// NOLINTEND(readability-convert-member-functions-to-static)
