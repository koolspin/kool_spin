// SPDX-License-Identifier: GPL-3.0-or-later

#include "slider_value.h"

#include <ks/ui_model/controls.h>
#include <ks/ui_model/session_line.h>
#include <ks/ui_model/text.h>

#include <QObject>
#include <QString>
#include <cstdint>
#include <string>
#include <utility>

namespace ks::ui {

namespace {

std::string text_of(ui_model::Slider slider, double value) {
    switch (slider) {
    case ui_model::Slider::Tempo:
        return ui_model::rate_text(value);
    case ui_model::Slider::Trim:
    case ui_model::Slider::MainLevel:
    case ui_model::Slider::HeadphoneLevel:
        return ui_model::level_text(value);
    case ui_model::Slider::Fader:
    case ui_model::Slider::CueMix:
    case ui_model::Slider::Crossfader:
        break;
    }
    return {};
}

/// One that shows `value`, as if the engine had said it.
ui_model::SliderControl fresh(ui_model::Slider slider, double value) noexcept {
    ui_model::SliderControl control{slider};
    control.update(value, 0, {});
    return control;
}

} // namespace

SliderValue::SliderValue(ui_model::Slider slider, double unknown, QObject* parent)
    : QObject{parent}, slider_{slider}, unknown_{unknown}, control_{fresh(slider, unknown)},
      position_{control_.position()},
      text_{QString::fromStdString(text_of(slider, control_.value()))} {}

void SliderValue::grab() {
    control_.grab();
    show();
}

void SliderValue::drag(double travel, bool fine) {
    control_.drag(travel, fine);
    show();
}

void SliderValue::let_go() {
    control_.let_go();
    show();
}

void SliderValue::wheel(double clicks, bool fine) {
    control_.wheel(clicks, fine);
    show();
}

void SliderValue::reset() {
    control_.reset();
    show();
}

void SliderValue::move(double travel) {
    control_.move(travel);
    show();
}

void SliderValue::follow(double value, std::uint64_t read,
                         ui_model::Clock::time_point now) noexcept {
    control_.update(value, read, now);
}

void SliderValue::sent(std::uint64_t sequence, ui_model::Clock::time_point now) noexcept {
    control_.sent(sequence, now);
}

void SliderValue::lose() noexcept {
    control_.lose();
}

void SliderValue::start_over() noexcept {
    control_ = fresh(slider_, unknown_);
}

void SliderValue::show() {
    const double position = control_.position();
    QString text = QString::fromStdString(text_of(slider_, control_.value()));
    if (position != position_ || text != text_) {
        position_ = position;
        text_ = std::move(text);
        Q_EMIT changed();
    }
}

} // namespace ks::ui
