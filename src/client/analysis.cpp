// SPDX-License-Identifier: GPL-3.0-or-later
#include <ks/client/analysis.h>

#include <ks/analysis/results.h>
#include <ks/ipc/messages.h>

#include <expected>
#include <string>

namespace ks::client {

// A stub until specs/analysis-job/spec.md's tests are approved.
std::expected<analysis::Analysis, std::string>
read_analysis(int /*segment*/, const ipc::msg::Analysis& /*summary*/) {
    return std::unexpected{std::string{"read_analysis() isn't written yet"}};
}

} // namespace ks::client
