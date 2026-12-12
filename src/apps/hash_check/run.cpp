// SPDX-License-Identifier: GPL-3.0-or-later
#include <ks/hash_check_app/run.h>

#include <ks/hash_check_app/options.h>

#include <ostream>

namespace ks::hash_check_app {

// Stubs, until the spec's acceptance tests are approved.

int run(const Invocation& /*invocation*/, std::ostream& /*out*/, std::ostream& /*err*/) {
    return kExitUsage;
}

int main_entry(int /*argc*/, char** /*argv*/, std::ostream& /*out*/, std::ostream& /*err*/) {
    return kExitUsage;
}

} // namespace ks::hash_check_app
