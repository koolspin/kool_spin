// SPDX-License-Identifier: GPL-3.0-or-later

#include "level_meter.h"

#include <ks/client/snapshot.h>
#include <ks/ui_model/session_line.h>

namespace ks::ui {

void LevelMeter::follow(const client::MeterInfo& meters, ui_model::Clock::time_point now) noexcept {
    meter_.follow(meters, now);
}

void LevelMeter::lose() noexcept {
    meter_.lose();
}

void LevelMeter::update(ui_model::Clock::time_point now) {
    const bool limiting = meter_.limiting(now);
    if (meter_.left() == left_ && meter_.right() == right_ && limiting == limiting_) {
        return;
    }
    left_ = meter_.left();
    right_ = meter_.right();
    limiting_ = limiting;
    Q_EMIT changed();
}

} // namespace ks::ui
