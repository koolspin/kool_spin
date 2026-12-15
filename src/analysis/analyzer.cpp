// SPDX-License-Identifier: GPL-3.0-or-later
#include <ks/analysis/analyzer.h>

#include <ks/analysis/results.h>

#include <cstdint>
#include <memory>
#include <span>

namespace ks::analysis {

// Stubs until specs/analysis-job/spec.md's tests are approved: an analyzer
// that finds nothing.

struct Analyzer::State {
    std::uint32_t rate = 0;
};

Analyzer::Analyzer(std::uint32_t rate) : state_{std::make_unique<State>(State{.rate = rate})} {}

Analyzer::Analyzer(Analyzer&&) noexcept = default;
Analyzer& Analyzer::operator=(Analyzer&&) noexcept = default;
Analyzer::~Analyzer() = default;

void Analyzer::add(std::span<const float> /*samples*/) {}

// NOLINTNEXTLINE(readability-convert-member-functions-to-static): a stub
Analysis Analyzer::finish() {
    return Analysis{};
}

} // namespace ks::analysis
