// SPDX-License-Identifier: GPL-3.0-or-later
// kool_spin's options for its UI (specs/ui-process/spec.md requirements 5, 6,
// 9, and 13).

#include <ks/supervisor/options.h>

#include <catch2/catch_test_macros.hpp>

#include <expected>
#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

namespace {

using ks::supervisor::Options;

std::expected<Options, std::string> parse(std::initializer_list<std::string_view> args) {
    const std::vector<std::string_view> all{args};
    return ks::supervisor::parse_options(all);
}

} // namespace

TEST_CASE("UI options: accepted", "[supervisor]") {
    const Options none = parse({}).value();
    CHECK_FALSE(none.ui);
    CHECK_FALSE(none.ui_program.has_value());
    CHECK_FALSE(none.ui_hang_timeout_ms.has_value());
    CHECK_FALSE(none.ui_start_timeout_ms.has_value());

    const Options all = parse({"--ui", "--ui-program", "/bin/true", "--ui-hang-timeout", "1",
                               "--ui-start-timeout", "3600000"})
                            .value();
    CHECK(all.ui);
    CHECK(all.ui_program == "/bin/true");
    CHECK(all.ui_hang_timeout_ms == 1);
    CHECK(all.ui_start_timeout_ms == 3'600'000);
}

TEST_CASE("UI options: refused", "[supervisor]") {
    CHECK_FALSE(parse({"--ui", "--ui"}).has_value());
    CHECK_FALSE(parse({"--ui-program"}).has_value());
    for (const std::string_view name : {"--ui-hang-timeout", "--ui-start-timeout"}) {
        CAPTURE(name);
        CHECK_FALSE(parse({name}).has_value());
        CHECK_FALSE(parse({name, "5", name, "5"}).has_value());
        for (const std::string_view value : {"", "0", "-1", "1.5", "3600001", "10s"}) {
            CAPTURE(value);
            CHECK_FALSE(parse({name, value}).has_value());
        }
    }
}

TEST_CASE("UI options: what a second launch ignores", "[supervisor]") {
    CHECK(parse({"--ui", "--runtime-dir", "/run/x"}).value().session_options.empty());
    CHECK(parse({"--ui", "--"}).value().session_options.empty());
    CHECK(parse({"--new-session", "--ui", "--track-memory", "64", "--", "--rate", "48000"})
              .value()
              .session_options ==
          std::vector<std::string>{"--new-session", "--track-memory", "the engine's options"});
}
