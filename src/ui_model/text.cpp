// SPDX-License-Identifier: GPL-3.0-or-later

#include <ks/ui_model/text.h>

#include <ks/client/snapshot.h>

#include <string>

// Stubs, until specs/ui-process/spec.md is built.

namespace ks::ui_model {

std::string time_text(double /*seconds*/) {
    return {};
}

std::string rate_text(double /*rate*/) {
    return {};
}

std::string output_text(const client::EngineInfo& /*engine*/) {
    return {};
}

} // namespace ks::ui_model
