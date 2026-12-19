// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Strict parsing of the numbers in the evaluation's files and options: digits
// with an optional fraction, nothing else. Reals go through std::strtod(),
// since not every standard library parses a double with from_chars()
// (CLAUDE.md).

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace ks::bpm_evaluation {

/// True if `text` is digits, then optionally a point and more digits.
inline bool is_decimal(std::string_view text) {
    const std::size_t point = text.find('.');
    const std::string_view whole = text.substr(0, point);
    const auto digits = [](std::string_view part) {
        return !part.empty() && part.size() <= 12 &&
               std::ranges::all_of(part, [](char c) { return c >= '0' && c <= '9'; });
    };
    return digits(whole) && (point == std::string_view::npos || digits(text.substr(point + 1)));
}

/// A decimal number, such as "129" or "129.00".
inline std::optional<double> parse_decimal(std::string_view text) {
    if (!is_decimal(text)) {
        return std::nullopt;
    }
    const std::string copy{text};
    // NOLINTNEXTLINE(misc-const-correctness): std::strtod's out-parameter is char**
    char* end = nullptr;
    const double value = std::strtod(copy.c_str(), &end);
    if (end != std::to_address(copy.end()) || !std::isfinite(value)) {
        return std::nullopt;
    }
    return value;
}

/// A tempo: a decimal above 0 and at most 10,000 BPM.
inline std::optional<double> parse_tempo(std::string_view text) {
    const std::optional<double> value = parse_decimal(text);
    if (!value || *value <= 0.0 || *value > 10'000.0) {
        return std::nullopt;
    }
    return value;
}

/// A whole number of digits, without a sign.
inline std::optional<std::uint64_t> parse_count(std::string_view text) {
    if (text.empty() || text.size() > 12 ||
        !std::ranges::all_of(text, [](char c) { return c >= '0' && c <= '9'; })) {
        return std::nullopt;
    }
    std::uint64_t value = 0;
    const auto [end, error] =
        std::from_chars(std::to_address(text.begin()), std::to_address(text.end()), value);
    if (error != std::errc{} || end != std::to_address(text.end())) {
        return std::nullopt;
    }
    return value;
}

/// A percentage with exactly two decimals, from "0.00" to "100.00", in
/// hundredths of a point.
inline std::optional<std::int64_t> parse_percentage(std::string_view text) {
    const std::size_t point = text.find('.');
    if (point == std::string_view::npos || point == 0 || point > 3 || text.size() != point + 3) {
        return std::nullopt;
    }
    const std::optional<std::uint64_t> whole = parse_count(text.substr(0, point));
    const std::optional<std::uint64_t> fraction = parse_count(text.substr(point + 1));
    if (!whole || !fraction || (point > 1 && text.front() == '0')) {
        return std::nullopt;
    }
    const auto value = static_cast<std::int64_t>((*whole * 100) + *fraction);
    if (value > 10'000) {
        return std::nullopt;
    }
    return value;
}

} // namespace ks::bpm_evaluation
