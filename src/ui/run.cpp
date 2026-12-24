// SPDX-License-Identifier: GPL-3.0-or-later

#include <ks/ui/run.h>

#include <ostream>

namespace ks::ui {

int main_entry(int& /*argc*/, char** /*argv*/, std::ostream& /*out*/, std::ostream& err) {
    err << "ks-ui: not built yet\n";
    return kExitFailed;
}

} // namespace ks::ui
