// SPDX-License-Identifier: GPL-3.0-or-later
// ks-engine's --backend pipewire (specs/pipewire-backend/spec.md
// requirement 17).
#include <ks/engine_app/options.h>

#include <catch2/catch_test_macros.hpp>

#include <expected>
#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

namespace {

/// Parses `args` after the options kool_spin always gives.
std::expected<ks::engine_app::Options, std::string>
parse(std::initializer_list<std::string_view> args) {
    std::vector<std::string_view> all{"--supervisor-fd", "3",   "--state-fd", "4",
                                      "--runtime-dir",   "/run"};
    all.insert(all.end(), args);
    return ks::engine_app::parse_options(all);
}

} // namespace

TEST_CASE("ks-engine takes --backend pipewire once", "[engine-app][options]") {
    const auto parsed = parse({"--backend", "pipewire", "--device", "1"});
    REQUIRE(parsed.has_value());
    CHECK(parsed->pipewire);
    CHECK_FALSE(parsed->paced);
    CHECK_FALSE(parsed->backend.has_value());

    for (const auto args :
         {std::initializer_list<std::string_view>{"--backend", "pipewire", "--backend", "null"},
          {"--backend", "null", "--backend", "pipewire"},
          {"--backend", "pipewire", "--backend", "paced"},
          {"--backend", "pipewire", "--backend", "pipewire"}}) {
        const auto twice = parse(args);
        REQUIRE_FALSE(twice.has_value());
        CHECK(twice.error() == "ks-engine: --backend given twice");
    }
    // Only the paced backend takes the test options.
    CHECK_FALSE(parse({"--backend", "pipewire", "--start-delay", "1"}).has_value());
}
