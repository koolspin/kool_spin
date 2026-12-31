// SPDX-License-Identifier: GPL-3.0-or-later

#include <ks/ui_model/meter.h>

#include <ks/client/snapshot.h>
#include <ks/ui_model/session_line.h>

namespace ks::ui_model {

// Stubs, until the acceptance tests are approved.

double meter_part_of_db(double /*db*/) noexcept {
    return 0.0;
}

double meter_part(double /*level*/) noexcept {
    return 0.0;
}

void Meter::follow(const client::MeterInfo& /*meters*/, Clock::time_point /*now*/) noexcept {}

void Meter::lose() noexcept {}

bool Meter::limiting(Clock::time_point /*now*/) const noexcept {
    return grown_.has_value();
}

} // namespace ks::ui_model
