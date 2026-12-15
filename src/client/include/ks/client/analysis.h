// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// Reading an analysis segment that a worker wrote
/// (specs/analysis-job/spec.md requirement 16; ADR 0004 §2: results are
/// untrusted).

#include <ks/analysis/results.h>
#include <ks/ipc/messages.h>

#include <expected>
#include <string>

namespace ks::client {

/// Maps the analysis segment `segment` read-only, checks its header and that
/// the mapping is at least ipc::kAnalysisSegmentSize, and copies `summary`'s
/// beats and waveform points out of it into private memory, reading each
/// value once. Only then does it check the copies: the beats increase
/// strictly, and each is below `summary.frames`. Returns the whole Analysis,
/// with the grid and the loudness from `summary`, or one line saying what was
/// wrong. `summary` is one that ipc::decode() accepted. `segment` is neither
/// closed nor kept.
[[nodiscard]] std::expected<analysis::Analysis, std::string>
read_analysis(int segment, const ipc::msg::Analysis& summary);

} // namespace ks::client
