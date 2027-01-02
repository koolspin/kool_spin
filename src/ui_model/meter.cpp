// SPDX-License-Identifier: GPL-3.0-or-later

#include <ks/ui_model/meter.h>

#include <ks/client/snapshot.h>
#include <ks/ui_model/session_line.h>

#include <algorithm>
#include <cmath>

namespace ks::ui_model {

double meter_part_of_db(double db) noexcept {
    if (!(db > kMeterLowDb)) { // NaN too.
        return 0.0;
    }
    return (std::min(db, kMeterHighDb) - kMeterLowDb) / (kMeterHighDb - kMeterLowDb);
}

double meter_part(double level) noexcept {
    if (!(level > 0.0)) { // NaN too.
        return 0.0;
    }
    return meter_part_of_db(20.0 * std::log10(level));
}

void Meter::follow(const client::MeterInfo& meters, Clock::time_point now) noexcept {
    left_ = meter_part(meters.main_left);
    right_ = meter_part(meters.main_right);
    if (limited_frames_ && meters.main_limited_frames > *limited_frames_) {
        grown_ = now;
    }
    limited_frames_ = meters.main_limited_frames;
}

void Meter::lose() noexcept {
    *this = {};
}

bool Meter::limiting(Clock::time_point now) const noexcept {
    return grown_ && now - *grown_ < kLimitHold;
}

} // namespace ks::ui_model
