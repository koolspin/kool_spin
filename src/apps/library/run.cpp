// SPDX-License-Identifier: GPL-3.0-or-later
// Stubs until the build loop implements specs/library-core/spec.md: the
// program does nothing, and fails.

#include <ks/library_app/run.h>

#include <ostream>

namespace ks::library_app {

int run(const Invocation& /*invocation*/, std::ostream& /*out*/, std::ostream& err) {
    err << "ks-library: not built yet\n";
    return kExitFailed;
}

int main_entry(int /*argc*/, const char* const* /*argv*/, std::ostream& /*out*/,
               std::ostream& err) {
    err << "ks-library: not built yet\n";
    return kExitFailed;
}

} // namespace ks::library_app
